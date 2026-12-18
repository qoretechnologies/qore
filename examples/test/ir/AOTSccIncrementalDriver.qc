# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the AOTSccIncrementalDriver-*.qtest tests: each runs one part of them, so that each takes a
# short time, and together they run every case (see addPartCase())
#
# They drive qore-qo-incremental against a fabricated object group whose compiler
# changes the dependency graph while it runs.
#
# This is the failure the SCC scheduler exists to survive: a compile rewrites
# its own depfile, qore-qo-source-order promotes depfile entries to required
# edges, and the strongly connected components are renumbered underneath every
# other builder.  A driver that carries a component index from one helper
# process to the next then compiles one source against another component's
# preload and publishes the result as if it were current.  These tests hold the
# driver to the two properties that prevent it: it addresses its component by a
# name that survives the transition, and it reports a transition as its own
# doing rather than as an external source edit.

class AOTSccIncrementalDriverBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin;
        string tools_dir;
        string source_order_tool;
        string incremental_tool;

        #! Above pid_max on every platform these tests run on, so it is dead.
        const DeadPid = 2147483647;

        #! a compiler fragment that publishes contracts derived from the source, so that an edit moves them
        const MovingContracts = "cksum < \"$src\" > \"$out.compile-contract.stamp\"\n"
            "cp \"$out.compile-contract.stamp\" \"$out.aggregate-contract.stamp\"";

        const MemberArtifactSuffixes = (
            "", ".status.json", ".content.stamp", ".compile-contract.stamp",
            ".aggregate-contract.stamp", ".stamp", ".source.manifest.json",
            ".source-parse-defines",
        );
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        tools_dir = normalize_dir(get_script_dir() + "/../../../tools");
        source_order_tool = tools_dir + DirSep + "qore-qo-source-order";
        incremental_tool = tools_dir + DirSep + "qore-qo-incremental";

        addPartCase(1, "a stale component compiles and publishes exactly once",
            \testPublishesOnceWithoutRetry());
        addPartCase(1, "a graph transition is survived without blaming the sources",
            \testGraphTransitionIsSurvivedAndAttributed());
        addPartCase(1, "a compile is preloaded from its own component's predecessors",
            \testPreloadFollowsTheComponentNotTheIndex());
        addPartCase(1, "a preload closes over content dependencies, not required edges alone",
            \testPreloadClosesOverContentDependencies());
        addPartCase(1, "a preload closes over what preloaded code needs at load time",
            \testPreloadClosesOverLoadRequirements());
        addPartCase(1, "an external source edit is still reported as one",
            \testExternalSourceEditIsReported());
        addPartCase(1, "a frozen graph removes the transition entirely",
            \testFrozenGraphRemovesTheTransition());
        addPartCase(1, "the coordinator plans, compiles and verifies against one graph",
            \testCoordinatorConvergesInOneInvocation());
        addPartCase(2, "a scheduled recipe uses the coordinator's currency rule",
            \testScheduledRecipeSharesTheCoordinatorsRule());
        addPartCase(2, "a scheduled recipe starts the shared parse it cannot replace",
            \testScheduledRecipeStartsTheSharedParseItCannotReplace());
        addPartCase(2, "a scheduled recipe parses only its own component",
            \testScheduledRecipeParsesOnlyItsOwnComponent());
        addPartCase(2, "a partial parse leaves for the next pass what a preloaded object stands between",
            \testSubsetParseIsConvex());
        addPartCase(2, "a preload failure on the default path falls back to the group's parse",
            \testPreloadFailureFallsBackToGroupParse());
        addPartCase(3, "a group configured without a shared parse still builds",
            \testScheduledRecipeBuildsAGroupWithoutASharedParse());
        addPartCase(3, "the bootstrap hands the stale set to the coordinator",
            \testBootstrapHandsTheStaleSetToTheCoordinator());
        addPartCase(3, "the bootstrap preserves descriptor 3 for the batch",
            \testBootstrapDescriptor());
        addPartCase(3, "a preset contention signal cannot bypass the batch lock",
            \testPresetContentionSignalCannotBypassBatchLock());
        addPartCase(3, "a stale component whose compile moves no contract is compiled without parsing the group",
            \testPlanCompilesFirstWhenNoContractMoves());
        addPartCase(3, "a stale component whose compile moves a widely followed contract parses the group after it",
            \testPlanParsesTheGroupWhenTheContractMoves());
        addPartCase(3, "a cascading invalidation is walked to convergence, not escalated",
            \testCascadingInvalidationIsWalkedToConvergence());
        addPartCase(3, "a pass that changes nothing escalates instead of looping",
            \testAPassThatChangesNothingEscalates());
        addPartCase(4, "a compile that records a new edge to a current provider converges",
            \testACompileThatDiscoversAnEdgeConverges());
        addPartCase(4, "a compile that closes a cycle is still published and then rebuilt",
            \testACompileThatClosesACycleIsRebuiltTogether());
        addPartCase(5, "the coordinator records what the group reads from outside it",
            \testCoordinatorRecordsExternalInputs());
        addPartCase(5, "the escalation floor follows what serves the band below it",
            \testEscalationFloorFollowsThePartialParse());
        addPartCase(6, "concurrent recipes publish one coherent generation",
            \testConcurrentRecipesPublishOneGeneration());
        addPartCase(6, "a lock left by a dead builder does not wedge the build",
            \testAbandonedLockDoesNotWedgeTheBuild());
        addPartCase(6, "a recipe that must have the group's parse is not handed the stale set",
            \testTheGroupParseIsNotAnsweredWithAHandOff());
        addPartCase(6, "an escalation behind a contended group lock still parses the group",
            \testEscalationBehindAContendedLockParsesTheGroup());
        addPartCase(7, "a plan that cannot converge names the components it left stale",
            \testAnUnconvergedPlanNamesTheStaleComponents());
        addPartCase(7, "adopting a current tree never reads as a partly stale one",
            \testAdoptingACurrentTreeIsNeverTorn());
        addPartCase(8, "standalone compiles are ordered after every stale component they preload",
            \testOrderSetFollowsThePreload());
        addPartCase(7, "a stale provider reached only over a content edge is compiled first",
            \testCoordinatorCompilesAPreloadedStaleProviderFirst());
        addPartCase(9, "a compile that read a stale peer in a content cycle falls back to the group's parse",
            \testContentCycleFailureFallsBackToGroupParse());

        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private write(string path, string body) {
        File f();
        f.open2(path, O_WRONLY | O_CREAT | O_TRUNC);
        f.write(body);
        f.close();
    }

    private string read(string path) {
        return is_file(path) ? ReadOnlyFile::readTextFile(path) : "";
    }

    private string isolatedSource(string name) {
        return sprintf("%%new-style\nstring sub %sFunc() {\n    return \"%s\";\n}\n",
            name, name);
    }

    #! Writes NAME's depfile so that it records a compile against \a providers.
    #! Writes one member's depfile with \a providers as required edges.
    /** \a content names providers recorded as DECLARATION contracts instead: what a compile
        records when it folds a provider's constant rather than importing a symbol from it.
        Those are deliberately not ordering edges -- promoting them would collapse the
        decomposition -- but a parse resolving against shells still needs them preloaded.
    */
    private writeDepfile(string qo_dir, string name, softlist<string> providers,
            *softlist<string> content) {
        list<string> deps = (dirname(qo_dir) + "/src/" + name + ".qc",);
        foreach string provider in (providers) {
            push deps, qo_dir + "/" + provider + ".qo.compile-contract.stamp";
        }
        foreach string provider in (content ?? ()) {
            push deps, qo_dir + "/" + provider + ".qo.aggregate-contract.stamp";
        }
        write(qo_dir + "/" + name + ".qo.d",
            qo_dir + "/" + name + ".qo.stamp:"
            + join("", (map " \\\n    " + $1, deps)) + "\n");
    }

    private writeArtifacts(string qo_dir, string name) {
        foreach string suffix in (MemberArtifactSuffixes) {
            write(qo_dir + "/" + name + ".qo" + suffix, name + suffix + "\n");
        }
        write(qo_dir + "/" + name + ".qo.idx.json",
            make_json(("source_parse_defines": ())) + "\n");
    }

    #! A group of four independent sources whose only edges come from depfiles.
    /** a and b are made mutually dependent, so they condense into one component
        and the decomposition is {a,b}, {c}, {d}.  Dropping one of those two
        depfile edges splits the pair and renumbers everything after it.
    */
    private hash<auto> fixture(string root, *softlist<string> compiled,
            bool cyclic = True, *list<string> extra) {
        string src_dir = root + "/src";
        string qo_dir = root + "/qo";
        mkdir(src_dir, 0777, True);
        mkdir(qo_dir, 0777, True);
        list<string> names = ("a", "b", "c", "d") + (extra ?? ());
        list<string> lines = ("format=1", "kind=qcc-object-group",
            "group=scc-driver-test");
        foreach string name in (names) {
            write(src_dir + "/" + name + ".qc", isolatedSource(name));
        }
        foreach string name in (names) {
            push lines, "input=" + src_dir + "/" + name + ".qc";
        }
        foreach string name in (names) {
            push lines, "output=" + qo_dir + "/" + name + ".qo";
        }
        write(qo_dir + "/.qcc-context", join("\n", lines) + "\n");
        foreach string name in (names) {
            writeArtifacts(qo_dir, name);
        }
        writeDepfile(qo_dir, "a", cyclic ? "b" : ());
        writeDepfile(qo_dir, "b", cyclic ? "a" : ());
        writeDepfile(qo_dir, "c", "a");
        writeDepfile(qo_dir, "d", ());
        foreach string name in (extra ?? ()) {
            writeDepfile(qo_dir, name, ());
        }
        # A component only counts as published once it has a generation record,
        # so the members that are meant to start out current get one.
        foreach string name in (compiled ?? ()) {
            hash<auto> component = componentFor(qo_dir, name);
            runTool(("--scc-publish", qo_dir + "/.qcc-context", component.key));
        }
        return ("root": root, "src_dir": src_dir, "qo_dir": qo_dir,
            "context": qo_dir + "/.qcc-context", "names": names);
    }

    #! Writes the stand-in for qcc-single.sh that the driver invokes.
    /** \a mutation is a shell fragment run once, on the first compile only,
        while the driver believes a compile is in progress.  That is the window
        a real qcc occupies when it rewrites its own depfile.
    */
    private string writeCompiler(hash<auto> fx, *string mutation, *string always) {
        string script = fx.qo_dir + "/qcc-single.sh";
        string log = fx.qo_dir + "/compiles.log";
        string once = fx.qo_dir + "/mutation.pending";
        string body = "#!/bin/sh\nset -e\n"
            + "src=$1\nout=$2\npreload_dir=$3\n"
            + "printf '%s %s\\n' \"$(basename \"$src\")\" \"$(basename \"$out\")\" >> "
            + sprintf("%y", log) + "\n"
            + "( cd \"$preload_dir\" && ls ) > \"$out.preload.observed\" 2>/dev/null "
            + "|| : > \"$out.preload.observed\"\n";
        if (exists mutation) {
            write(once, "pending\n");
            # The claim is one rename, not a test followed by a removal.  These
            # compiles run concurrently, so two of them can pass the same
            # existence test; the loser then removes a file that is already
            # gone, and `rm -f` does not make that harmless everywhere --
            # busybox reports an ENOENT unlink that follows a successful lstat
            # and exits non-zero, which under `set -e` fails that compile
            # instead of running the mutation once.  GNU coreutils ignores the
            # same errno, which is why only the musl/busybox jobs ever saw it.
            # rename(2) has exactly one winner and cannot fail that way.
            body += "if mv " + sprintf("%y", once) + " "
                + sprintf("%y", once + ".taken") + " 2>/dev/null; then\n"
                + mutation + "\nfi\n";
        }
        foreach string suffix in (MemberArtifactSuffixes) {
            body += "printf 'compiled\\n' > \"$out" + suffix + "\"\n";
        }
        body += "printf '%s\\n' '{\"source_parse_defines\": []}' > \"$out.idx.json\"\n";
        if (exists always) {
            # Unlike \a mutation this runs on EVERY compile, and after the
            # artifacts are written, so it can leave output a settled compiler
            # would not.
            body += always + "\n";
        }
        write(script, body);
        chmod(script, 0755);
        return script;
    }

    #! Writes the stand-in for qcc-batch.sh: one parse that writes the group.
    /** The batch is the only builder for a component that spans several sources,
        and the one the coordinator selects for a broad invalidation.  It writes
        every member of the group, which is what makes "the group was built as
        one unit" observable in the same compile log the standalone path uses.
    */
    private string writeBatchCompiler(hash<auto> fx) {
        string script = fx.qo_dir + "/qcc-batch.sh";
        string log = fx.qo_dir + "/compiles.log";
        string body = "#!/bin/sh\nset -e\n";
        foreach string name in (fx.names) {
            string out = fx.qo_dir + "/" + name + ".qo";
            body += "printf 'batch %s\\n' " + sprintf("%y", name + ".qo") + " >> "
                + sprintf("%y", log) + "\n";
            foreach string suffix in (MemberArtifactSuffixes) {
                body += "printf 'compiled\\n' > " + sprintf("%y", out + suffix) + "\n";
            }
            body += "printf '%s\\n' '{\"source_parse_defines\": []}' > "
                + sprintf("%y", out + ".idx.json") + "\n";
        }
        write(script, body);
        chmod(script, 0755);
        return script;
    }

    #! A stand-in for qcc-subset.sh: compiles exactly the sources it is given.
    /** The real script takes the preload directory as its first argument, parses
        the sources that follow together, and resolves what it did not compile
        from the objects staged in that directory.  What matters to the driver is
        which sources reach it, so the stand-in drops the directory, logs them and
        writes the artifacts each one publishes.
    */
    private string writeSubsetCompiler(hash<auto> fx) {
        string script = fx.qo_dir + "/qcc-subset.sh";
        string log = fx.qo_dir + "/compiles.log";
        string body = "#!/bin/sh\nset -e\npreload_dir=$1\nshift\n"
            + "for src in \"$@\"; do\n"
            + "    name=$(basename \"$src\" .qc)\n"
            + "    out=" + sprintf("%y", fx.qo_dir) + "/$name.qo\n"
            + "    printf 'subset %s\\n' \"$name.qo\" >> " + sprintf("%y", log) + "\n";
        foreach string suffix in (MemberArtifactSuffixes) {
            body += "    printf 'compiled\\n' > \"$out" + suffix + "\"\n";
        }
        body += "    printf '%s\\n' '{\"source_parse_defines\": []}' > \"$out.idx.json\"\n"
            + "done\n";
        write(script, body);
        chmod(script, 0755);
        return script;
    }

    private hash<auto> runTool(softlist<string> args) {
        list<string> command = (sprintf("%y", qore_bin), sprintf("%y", source_order_tool));
        foreach string arg in (args) {
            push command, sprintf("%y", arg);
        }
        string output = backquote("{ " + join(" ", command) + "; } 2>&1; echo \"rc=$?\"");
        int marker = output.rfind("rc=");
        return ("output": output.substr(0, marker),
            "rc": output.substr(marker + 3).toInt());
    }

    private hash<auto> componentFor(string qo_dir, string name) {
        hash<auto> result = runTool(("--scc-for", qo_dir + "/.qcc-context",
            qo_dir + "/" + name + ".qo"));
        assertEq(0, result.rc, "--scc-for " + name + ": " + result.output);
        list<string> fields = trim(result.output).split("\t");
        return ("index": fields[0], "key": fields[1], "size": fields[2]);
    }

    private string graphGeneration(hash<auto> fx) {
        hash<auto> result = runTool(("--scc-graph-generation", fx.context));
        assertEq(0, result.rc, "--scc-graph-generation: " + result.output);
        return trim(result.output);
    }

    #! Runs the driver the way qore-qo-incremental-plan runs it for a stale component.
    /** \a path_prefix is prepended to PATH, which is how a test replaces one of
        the utilities the driver shells out to.
    */
    private hash<auto> drive(hash<auto> fx, string name, hash<auto> component,
            *string snapshot, *string path_prefix) {
        string qo_dir = fx.qo_dir;
        string command = exists path_prefix
            ? sprintf("PATH=%y ", path_prefix + ":" + ENV.PATH)
            : "";
        command += sprintf(
            "QORE_QCC_PLANNED_STALE=1 QORE_QCC_COMPONENT_INDEX=%y "
            "QORE_QCC_COMPONENT_KEY=%y QORE_QCC_COMPONENT_SIZE=%y "
            "QORE_QCC_COMPONENT_LOCK=%y QORE_QCC_PREREQUISITES_READY=1 "
            "QORE_QCC_QORE_EXECUTABLE=%y QORE_QCC_SOURCE_ORDER_HELPER=%y ",
            component.index, component.key, component.size,
            qo_dir + "/.qcc-scc/" + component.key + ".lock",
            qore_bin, source_order_tool);
        if (exists snapshot) {
            command += sprintf("QORE_QCC_GRAPH_SNAPSHOT=%y ", snapshot);
        }
        command += sprintf("%y %y %y %y", incremental_tool,
            qo_dir + "/" + name + ".qo", fx.src_dir + "/" + name + ".qc",
            qo_dir + "/qcc-single.sh");
        string output = backquote("{ " + command + "; } 2>&1; echo \"rc=$?\"");
        int marker = output.rfind("rc=");
        return ("output": output.substr(0, marker),
            "rc": output.substr(marker + 3).toInt());
    }

    #! Runs the group coordinator the way the build's plan target does.
    /** \a batch_bootstrap_helper replaces the helper the coordinator starts its
        group parse with, which is how a test puts something between that parse
        and the verification that follows it.
    */
    private hash<auto> plan(hash<auto> fx, *string extra_env,
            *string batch_bootstrap_helper) {
        string qo_dir = fx.qo_dir;
        # The coordinator refuses to start without a batch script.  A test that
        # expects the shared parse installs a working one first; for every other
        # test this stand-in is never invoked, and says so loudly if the plan
        # ever reaches for it.
        if (!is_file(qo_dir + "/qcc-batch.sh")) {
            write(qo_dir + "/qcc-batch.sh",
                "#!/bin/sh\necho 'the plan should not have needed the batch' >&2\nexit 9\n");
            chmod(qo_dir + "/qcc-batch.sh", 0755);
        }
        # A component published before the group's last shared parse is stale by
        # definition, so the stamp that dates that parse has to exist for any
        # component to be able to reach currency at all.
        if (!is_file(qo_dir + "/.qcc-batch-bootstrap.stamp")) {
            write(qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        }
        string command = sprintf("%sQORE_QCC_QORE_EXECUTABLE=%y QORE_QCC_GRAPH_SNAPSHOT=%y "
            "%y %y %y %y %y %y %y %y %y",
            exists extra_env ? extra_env + " " : "",
            qore_bin, fx.context + ".graph-snapshot.json",
            tools_dir + DirSep + "qore-qo-incremental-plan",
            fx.context, qo_dir + "/.qcc-incremental-plan.stamp",
            qo_dir + "/.qcc-batch-bootstrap.stamp", qo_dir + "/qcc-batch.sh",
            qo_dir + "/qcc-single.sh", source_order_tool, incremental_tool,
            batch_bootstrap_helper ?? (tools_dir + DirSep + "qore-qo-batch-bootstrap"));
        string output = backquote("{ " + command + "; } 2>&1; echo \"rc=$?\"");
        int marker = output.rfind("rc=");
        return ("output": output.substr(0, marker),
            "rc": output.substr(marker + 3).toInt());
    }

    #! Runs the bootstrap recipe the way CMake's custom command does.
    private hash<auto> bootstrap(hash<auto> fx, *string extra_env) {
        string qo_dir = fx.qo_dir;
        string command = sprintf("%sQORE_QCC_QORE_EXECUTABLE=%y %y %y %y %y %y",
            exists extra_env ? extra_env + " " : "",
            qore_bin, tools_dir + DirSep + "qore-qo-batch-bootstrap",
            fx.context, qo_dir + "/.qcc-batch-bootstrap.stamp",
            qo_dir + "/qcc-batch.sh", source_order_tool);
        string output = backquote("{ " + command + "; } 2>&1; echo \"rc=$?\"");
        int marker = output.rfind("rc=");
        return ("output": output.substr(0, marker),
            "rc": output.substr(marker + 3).toInt());
    }

    private *hash<auto> record(hash<auto> fx, string key) {
        string path = fx.qo_dir + "/.qcc-scc/" + key + ".generation.json";
        return is_file(path) ? parse_json(read(path)) : NOTHING;
    }

    private list<string> compiles(hash<auto> fx) {
        list<string> result = ();
        foreach string line in (read(fx.qo_dir + "/compiles.log").split("\n")) {
            if (line) {
                push result, line;
            }
        }
        return result;
    }

    testPublishesOnceWithoutRetry() {
        TmpDir tmp("qore-aot-driver-once-");
        hash<auto> fx = fixture(tmp.path);
        writeCompiler(fx);

        hash<auto> component = componentFor(fx.qo_dir, "d");
        string generation = graphGeneration(fx);
        string lock = fx.qo_dir + "/.qcc-scc/" + component.key + ".lock";
        assertFalse(is_file(lock), "no lock exists before the build");
        hash<auto> result = drive(fx, "d", component);

        assertEq(0, result.rc, "the driver succeeds: " + result.output);
        # The compile runs inside a process holding an exclusive fcntl lock on this
        # file, so the file has to be there afterwards: it is created to be locked,
        # and never removed, because the lock belongs to the open file description
        # rather than to the path.
        assertTrue(is_file(lock),
            "the component's compile ran under a lock on its own lock file");
        assertEq(("d.qc d.qo",), compiles(fx),
            "the component is compiled exactly once");
        assertEq(-1, result.output.find("moved"),
            "no source movement is reported: " + result.output);
        assertEq(-1, result.output.find("rebuilding"),
            "no rebuild is required: " + result.output);
        *hash<auto> published = record(fx, component.key);
        assertTrue(exists published, "the component's generation record is published");
        assertEq(component.key, published.scc, "the record names the component");
        assertEq(generation, published.graph_generation,
            "the record names the graph the compile was planned against");
    }

    testGraphTransitionIsSurvivedAndAttributed() {
        TmpDir tmp("qore-aot-driver-transition-");
        hash<auto> fx = fixture(tmp.path, ("a", "c"));
        string qo_dir = fx.qo_dir;

        hash<auto> before = componentFor(qo_dir, "d");
        hash<auto> neighbour = componentFor(qo_dir, "c");
        assertNeq(before.key, neighbour.key, "d and c are distinct components");

        # While d compiles, b stops depending on a.  The cycle splits, every
        # component after it is renumbered, and d's old index comes to name c.
        writeCompiler(fx, "printf '%s' " + sprintf("%y",
            qo_dir + "/b.qo.stamp: " + fx.src_dir + "/b.qc\n") + " > "
            + sprintf("%y", qo_dir + "/b.qo.d"));
        string neighbour_generation = record(fx, neighbour.key).generation;

        hash<auto> result = drive(fx, "d", before);
        assertEq(0, result.rc, "the driver converges: " + result.output);

        hash<auto> after = componentFor(qo_dir, "d");
        assertEq(before.key, after.key, "d keeps its component key");
        assertNeq(before.index, after.index,
            "the transition really did renumber the components");
        assertEq(before.index, componentFor(qo_dir, "c").index,
            "d's old index now names c, which is what an index-addressed driver "
                "would have published");

        # The driver must have said what actually happened.
        assertTrue(result.output.find("dependency graph changed") >= 0,
            "the transition is reported as a graph change: " + result.output);
        assertEq(-1, result.output.find("something other than this build"),
            "nothing outside the build is blamed: " + result.output);
        assertEq(("d.qc d.qo", "d.qc d.qo"), compiles(fx),
            "only d is compiled, once per attempt, and c is never compiled");

        # Publication landed on d, and c -- the component that inherited d's old
        # index -- was not republished behind its own back.
        *hash<auto> published = record(fx, after.key);
        assertTrue(exists published, "d's generation record is published");
        assertEq(graphGeneration(fx), published.graph_generation,
            "d is published against the graph that superseded the plan");
        assertEq(neighbour_generation, record(fx, neighbour.key).generation,
            "c's published generation is untouched");
    }

    testPreloadFollowsTheComponentNotTheIndex() {
        TmpDir tmp("qore-aot-driver-preload-");
        hash<auto> fx = fixture(tmp.path, ("a",));
        string qo_dir = fx.qo_dir;

        # c requires a, which is in the a<->b component, so c must be compiled
        # against both members of that component and nothing else.
        hash<auto> component = componentFor(qo_dir, "c");
        writeCompiler(fx);
        assertEq(0, drive(fx, "c", component).rc, "c compiles");

        list<string> preloaded = ();
        foreach string line in (read(qo_dir + "/c.qo.preload.observed").split("\n")) {
            if (line) {
                push preloaded, line;
            }
        }
        assertEq(("a.qo", "a.qo.compile-contract.stamp", "a.qo.idx.json",
            "b.qo", "b.qo.compile-contract.stamp", "b.qo.idx.json"),
            sort(preloaded),
            "the preload holds every member of c's one predecessor component");
    }

    #! A preload must reach a provider that only a CONTENT dependency names.
    /** A compile records a provider's compile contract when it imports a symbol from it, and only
        its declaration contract when it folds a constant or resolves a type from it.  The second
        kind is deliberately not an ordering edge: promoting it would make a comment in a widely
        folded source rebuild every consumer, and it collapsed one 875-source group from 820
        components to 435.  But the preload closure is a different question from the ordering, and
        walking required edges alone left those providers out of the parse entirely.

        Here `a` folds a constant declared in `e`, and `c` requires `a`.  Nothing connects `c` to
        `e` over a required edge, yet `a`'s object carries a reference to `e`'s constant, so a
        compile of `c` that preloads `a` without `e` cannot resolve it.
    */
    testPreloadClosesOverContentDependencies() {
        TmpDir tmp("qore-aot-driver-preload-content-");
        hash<auto> fx = fixture(tmp.path, (), True, ("e",));
        string qo_dir = fx.qo_dir;

        # a folds a constant declared in e; b is a's cycle peer, c requires a
        writeDepfile(qo_dir, "a", "b", "e");

        hash<auto> component = componentFor(qo_dir, "c");
        hash<auto> result = runTool(("--scc-preload", fx.context, component.key));
        assertEq(0, result.rc, "--scc-preload for c: " + result.output);
        list<string> preloaded = ();
        foreach string line in (result.output.split("\n")) {
            if (trim(line)) {
                push preloaded, basename(trim(line));
            }
        }
        assertEq(("a.qo", "b.qo", "e.qo"), sort(preloaded),
            "the preload reaches the content-dependency provider of a required prerequisite: "
                + result.output);
        assertEq(-1, result.output.find("/c.qo"),
            "a component is never preloaded with its own members: " + result.output);
        assertEq(-1, result.output.find("/d.qo"),
            "an unrelated member is not preloaded: " + result.output);

        # widening the preload must not merge components: e stays its own component, and c's
        # required prerequisites are still the a<->b cycle alone
        hash<auto> prerequisites = runTool(("--scc-prerequisites", fx.context, component.key));
        assertEq(0, prerequisites.rc, "--scc-prerequisites for c: " + prerequisites.output);
        assertEq(-1, prerequisites.output.find("\te"),
            "a content dependency is not promoted to an ordering edge: " + prerequisites.output);
        assertEq(1, componentFor(qo_dir, "e").size.toInt(),
            "the content-dependency provider keeps its own component");
    }

    #! Writes NAME's load-requires sidecar naming \a sources, as qcc writes it.
    private writeLoadRequires(string qo_dir, string name, list<string> sources) {
        string body = "format=1\n";
        foreach string source in (sources) {
            body += sprintf("require\t%d:%s\n", source.size(), source);
        }
        write(qo_dir + "/" + name + ".qo.load-requires", body);
    }

    #! The basenames --scc-preload prints for NAME's component.
    private list<string> preloadNames(hash<auto> fx, string name) {
        hash<auto> result = runTool(("--scc-preload", fx.context, componentFor(fx.qo_dir, name).key));
        assertEq(0, result.rc, "--scc-preload for " + name + ": " + result.output);
        return sort(map basename(trim($1)), result.output.split("\n"), trim($1));
    }

    #! A preload must reach what the code of a preloaded object calls, not only what it depends on.
    /** Parse commit runs initializers, and code they reach in a preloaded object registers only in a
        Program declaring every class and function it calls.  A late-bound call leaves neither a
        required edge nor a content dependency -- it bakes nothing of its target -- so qcc records
        those providers beside the object, and the closure follows them like the other two.

        Here `a` calls into `e`, and `e` into `f`, recorded only as load requirements; `c` requires
        `a`.  A compile of `c` preloads `a`, so it needs `e` and, through it, `f`.
    */
    testPreloadClosesOverLoadRequirements() {
        TmpDir tmp("qore-aot-driver-preload-load-");
        hash<auto> fx = fixture(tmp.path, (), True, ("e", "f"));
        string qo_dir = fx.qo_dir;
        assertEq(("a.qo", "b.qo"), preloadNames(fx, "c"), "the preload before any load requirement is recorded");

        writeLoadRequires(qo_dir, "a", (fx.src_dir + "/e.qc",));
        writeLoadRequires(qo_dir, "e", (fx.src_dir + "/f.qc",));
        assertEq(("a.qo", "b.qo", "e.qo", "f.qo"), preloadNames(fx, "c"),
            "the preload reaches what preloaded code calls, transitively");
        assertEq(("e.qo", "f.qo"), preloadNames(fx, "a"),
            "a component's own load requirements are preloaded for it");

        # a source outside the group, and a record that cannot be read, add nothing
        writeLoadRequires(qo_dir, "d", (tmp.path + "/elsewhere.qc",));
        assertEq(0, preloadNames(fx, "d").size(), "a provider outside the group is not a member to preload");
        write(qo_dir + "/e.qo.load-requires", "not a record\n");
        assertEq(("a.qo", "b.qo", "e.qo"), preloadNames(fx, "c"),
            "an unreadable record contributes nothing");

        # load requirements are not ordering edges: no component merges and nothing is promoted
        writeLoadRequires(qo_dir, "e", (fx.src_dir + "/c.qc",));
        assertEq(1, componentFor(qo_dir, "e").size.toInt(), "a load requirement does not merge components");
        hash<auto> prerequisites = runTool(("--scc-prerequisites", fx.context, componentFor(qo_dir, "c").key));
        assertEq(0, prerequisites.rc, "--scc-prerequisites for c: " + prerequisites.output);
        assertEq(-1, prerequisites.output.find("\te"),
            "a load requirement is not promoted to an ordering edge: " + prerequisites.output);
        assertEq(("a.qo", "b.qo", "e.qo"), preloadNames(fx, "c"),
            "a component is never preloaded with its own members, even when preloaded code calls into it");
    }

    testExternalSourceEditIsReported() {
        TmpDir tmp("qore-aot-driver-edit-");
        hash<auto> fx = fixture(tmp.path);
        string qo_dir = fx.qo_dir;

        # An agent outside the build rewrites the member source while the
        # compiler is reading it, every time.  No amount of rebuilding can order
        # that, so the driver must stop and say so.
        string compiler = writeCompiler(fx);
        write(compiler, read(compiler)
            + "printf '# edited %s\\n' \"$$\" >> " + sprintf("%y",
                fx.src_dir + "/d.qc") + "\n");

        hash<auto> component = componentFor(qo_dir, "d");
        hash<auto> result = drive(fx, "d", component);

        assertEq(1, result.rc, "the driver fails: " + result.output);
        assertTrue(result.output.find("moved during compilation") >= 0,
            "the first attempt reports moved sources: " + result.output);
        assertTrue(result.output.find("something other than this build") >= 0,
            "the second attempt names the external agent: " + result.output);
        assertEq(-1, result.output.find("dependency graph"),
            "the build does not blame its own graph: " + result.output);
        assertEq(2, compiles(fx).size(),
            "the component is rebuilt exactly once before the driver gives up");
        assertFalse(exists record(fx, component.key),
            "nothing is published from an unpublishable compile");
    }

    #! The same race as above, with the graph frozen for the build step.
    /** Surviving a transition is the fallback.  Not having one is the fix: while
        the graph is frozen, a compile's own depfile rewrite is invisible to
        every other worker until the coordinator crosses to the next generation,
        so one invocation succeeds with no retry and no diagnostic.
    */
    testFrozenGraphRemovesTheTransition() {
        TmpDir tmp("qore-aot-driver-frozen-");
        hash<auto> fx = fixture(tmp.path, ("a", "c"));
        string qo_dir = fx.qo_dir;
        string snapshot = tmp.path + "/graph-snapshot.json";

        hash<auto> frozen = runTool(("--scc-freeze-graph", snapshot, fx.context));
        assertEq(0, frozen.rc, "the graph freezes: " + frozen.output);

        hash<auto> component = componentFor(qo_dir, "d");
        writeCompiler(fx, "printf '%s' " + sprintf("%y",
            qo_dir + "/b.qo.stamp: " + fx.src_dir + "/b.qc\n") + " > "
            + sprintf("%y", qo_dir + "/b.qo.d"));

        hash<auto> result = drive(fx, "d", component, snapshot);
        assertEq(0, result.rc, "the driver succeeds: " + result.output);
        assertEq(("d.qc d.qo",), compiles(fx),
            "the mid-compile depfile rewrite costs no rebuild");
        assertEq(-1, result.output.find("dependency graph"),
            "no transition is reported at all: " + result.output);
        assertEq(-1, result.output.find("moved"),
            "and nothing is reported as moved: " + result.output);
        assertEq(trim(frozen.output), record(fx, component.key).graph_generation,
            "publication names the frozen graph, not the one the compile left");
    }

    testCoordinatorConvergesInOneInvocation() {
        TmpDir tmp("qore-aot-driver-plan-");
        # Every component a singleton, so the plan stays on the incremental path
        # instead of delegating to the shared parse.
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeCompiler(fx);

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertTrue(is_file(fx.qo_dir + "/.qcc-incremental-plan.stamp"),
            "the plan stamp is written");
        assertTrue(is_file(fx.context + ".graph-snapshot.json"),
            "the coordinator leaves the graph it verified against frozen");
        assertTrue(result.output.find("scheduling against dependency graph") >= 0,
            "the coordinator says which graph it scheduled against: " + result.output);

        assertEq(("a.qc a.qo", "b.qc b.qo", "c.qc c.qo", "d.qc d.qo"),
            sort(compiles(fx)),
            "every stale component is compiled exactly once");
        assertEq(-1, result.output.find("moved"),
            "no source movement is reported: " + result.output);
        assertEq(-1, result.output.find("rebuilding"),
            "no component needs a rebuild: " + result.output);

        # Requirement of a coherent build: every published record names the one
        # graph generation the coordinator finished on.
        hash<auto> generation = runTool(("--scc-graph-generation", fx.context));
        assertEq(0, generation.rc, "the graph generation is readable");
        int published = 0;
        foreach string name in (fx.names) {
            hash<auto> component = componentFor(fx.qo_dir, name);
            *hash<auto> committed = record(fx, component.key);
            assertTrue(exists committed, name + " is published");
            assertEq(trim(generation.output), committed.graph_generation,
                name + " is published against the coordinator's final graph");
            ++published;
        }
        assertEq(4, published, "all four components are published");

        # A second invocation with nothing changed must do nothing at all.
        hash<auto> again = plan(fx);
        assertEq(0, again.rc, "the second invocation succeeds: " + again.output);
        assertEq(4, compiles(fx).size(),
            "a no-op build compiles nothing: " + again.output);

        # And the object recipes that run behind the coordinator must agree with
        # it, or the group compiles a second time in parallel behind its back.
        foreach string name in (fx.names) {
            hash<auto> component = componentFor(fx.qo_dir, name);
            hash<auto> verified = recipe(fx, name, component);
            assertEq(0, verified.rc, name + " recipe succeeds: " + verified.output);
        }
        assertEq(4, compiles(fx).size(),
            "no object recipe compiles behind the coordinator");
    }

    #! Runs the driver the way the build's per-object recipe runs it.
    /** The distinguishing input is QORE_QCC_PREREQUISITES_ORDERED: it says the
        group coordinator already scheduled this group, which makes the recipe a
        verifier rather than a second scheduler.
    */
    private hash<auto> recipe(hash<auto> fx, string name, hash<auto> component,
            *string subset_script) {
        string qo_dir = fx.qo_dir;
        # The partial parse is opt-in while a preloaded shell can carry a
        # declaration the parse itself makes; a caller that hands the recipe a
        # subset script is asking for it.
        string command = exists subset_script
            ? sprintf("QORE_QCC_SUBSET_PARSE=1 QORE_QCC_SUBSET_SCRIPT=%y ",
                subset_script)
            : "";
        command += sprintf(
            "QORE_QCC_PREREQUISITES_ORDERED=1 QORE_QCC_BATCH_BOOTSTRAP_STAMP=%y "
            "QORE_QCC_QORE_EXECUTABLE=%y QORE_QCC_SOURCE_ORDER_HELPER=%y "
            "QORE_QCC_BATCH_BOOTSTRAP_HELPER=%y QORE_QCC_GRAPH_SNAPSHOT=%y %y %y %y %y",
            qo_dir + "/.qcc-batch-bootstrap.stamp", qore_bin, source_order_tool,
            tools_dir + DirSep + "qore-qo-batch-bootstrap",
            fx.context + ".graph-snapshot.json", incremental_tool,
            qo_dir + "/" + name + ".qo", fx.src_dir + "/" + name + ".qc",
            qo_dir + "/qcc-single.sh");
        string output = backquote("{ " + command + "; } 2>&1; echo \"rc=$?\"");
        int marker = output.rfind("rc=");
        return ("output": output.substr(0, marker),
            "rc": output.substr(marker + 3).toInt());
    }

    #! A build input from outside the group must not split the two schedulers.
    /** The coordinator leaves those files to the build tool, which takes them as
        dependencies of its plan target.  A recipe that judged them itself would
        find its component stale after the coordinator found the whole group
        current, and every recipe in the group would reach that conclusion at
        once -- the concurrent fan-out the coordinator exists to replace.
    */
    testScheduledRecipeSharesTheCoordinatorsRule() {
        TmpDir tmp("qore-aot-driver-rule-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeCompiler(fx);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");
        assertEq(4, compiles(fx).size(), "one compile per component");

        # A depfile input from outside the group, newer than every published
        # object: the toolchain moving under a build that has already been
        # planned.  CMake reaches the coordinator when this happens; the recipe
        # must not reach a different verdict on its own.
        string external = tmp.path + "/toolchain.stamp";
        write(external, "newer\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.d",
                ReadOnlyFile::readTextFile(fx.qo_dir + "/" + name + ".qo.d")
                    + "    " + external + "\n");
        }

        hash<auto> component = componentFor(fx.qo_dir, "d");

        # The two rules genuinely disagree here, which is what made the two
        # schedulers diverge.  The stricter one remains available to callers
        # entitled to schedule for themselves.
        assertEq(1, runTool(("--scc-current", fx.context, component.key)).rc,
            "an unscoped currency probe weighs external build inputs");
        assertEq(0, runTool(("--source-deps-only", "--scc-current", fx.context,
            component.key)).rc,
            "the coordinator's rule leaves them to the build tool");

        # The recipe must take the coordinator's side of that disagreement.
        hash<auto> verified = recipe(fx, "d", component);
        assertEq(0, verified.rc, "the scheduled recipe succeeds: " + verified.output);
        assertEq(4, compiles(fx).size(),
            "the scheduled recipe does not compile behind the coordinator");
    }

    #! Part of a group being stale is the coordinator's decision to make.
    /** The bootstrap recipe runs before the coordinator and used to parse the
        whole group for ANY staleness, so a module timestamp or one missing
        generation record reparsed every source before the coordinator was ever
        consulted.  It now reports what it found in the vocabulary currency
        already speaks: the members it found current get a stamp newer than the
        ordering token, and the ones it did not keep the older one, which is what
        "belongs to a previous bootstrap" means to every reader of that tree.
    */
    testBootstrapHandsTheStaleSetToTheCoordinator() {
        TmpDir tmp("qore-aot-driver-handover-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeCompiler(fx);
        # A tripwire, not a builder: reaching the group's shared parse for one
        # stale component is the behaviour this replaces.
        write(fx.qo_dir + "/qcc-batch.sh",
            "#!/bin/sh\necho 'the bootstrap should not have parsed the group' >&2\nexit 9\n");
        chmod(fx.qo_dir + "/qcc-batch.sh", 0755);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");

        hash<auto> stale = componentFor(fx.qo_dir, "d");
        unlink(fx.qo_dir + "/.qcc-scc/" + stale.key + ".generation.json");

        hash<auto> result = bootstrap(fx);
        assertEq(0, result.rc, "the bootstrap succeeds: " + result.output);
        assertEq(-1, result.output.find("one shared parse"),
            "and does not parse the group for one stale component: "
                + result.output);

        date token = hstat(fx.qo_dir + "/.qcc-batch-bootstrap.stamp").mtime;
        assertTrue(hstat(fx.qo_dir + "/d.qo.stamp").mtime < token,
            "the stale component stays older than the ordering token");
        foreach string name in (fx.names) {
            if (name == "d") {
                continue;
            }
            assertTrue(hstat(fx.qo_dir + "/" + name + ".qo.stamp").mtime >= token,
                sprintf("current member %s is dated after the token", name));
        }

        # And the coordinator that runs next rebuilds exactly that component.
        int before = compiles(fx).size();
        assertEq(0, plan(fx).rc, "the coordinator rebuilds what was handed to it");
        assertEq(before + 1, compiles(fx).size(),
            "one compile, for the one component that was stale: "
                + compiles(fx).join(", "));
    }

    testBootstrapDescriptor() {
        TmpDir tmp("qore-aot-driver-descriptor-");
        hash<auto> fx = fixture(tmp.path);
        string script = writeBatchCompiler(fx);
        write(script, "[ -e /dev/fd/3 ] || exit 9\n" + read(script));
        hash<auto> result = bootstrap(fx, sprintf("3<%y", fx.context));
        assertEq(0, result.rc, "the batch inherits descriptor 3: " + result.output);
        assertTrue(compiles(fx).size() > 0, "the bootstrap ran the batch");
    }

    #! The lock helper's contention result is data, not a re-exec marker.
    /** A parent environment can legitimately contain QORE_QO_LOCK_WAITED from an
        outer lock.  Treating any non-empty value as proof that this process holds
        the group lock lets even the normal uncontended value 0 bypass the lock.
        The private batch marker is set only on the lock-helper re-execution; the
        public contention signal remains free to describe either lock operation.
    */
    testPresetContentionSignalCannotBypassBatchLock() {
        TmpDir tmp("qore-aot-driver-preset-lock-waited-");
        hash<auto> fx = fixture(tmp.path);
        writeBatchCompiler(fx);

        string lock = fx.qo_dir + "/.qcc-batch-bootstrap.stamp.lock";
        assertFalse(is_file(lock), "the group lock file starts absent");
        hash<auto> result = bootstrap(fx, "QORE_QO_LOCK_WAITED=0");
        assertEq(0, result.rc, "the bootstrap succeeds: " + result.output);
        assertTrue(is_file(lock),
            "a preset contention signal does not bypass the lock helper");
        assertEq(fx.names.size(), compiles(fx).size(),
            "the locked shared parse writes every group member");
    }

    #! The batch decision is made from the contracts that a compile moves, not from what it could reach.
    /** A component's generation names its own sources and the contracts its direct predecessors published, so
        editing one widely required source leaves one component stale.  Its consumers go stale only if its compile
        moves a contract they follow: an edit to a body, a comment or a default that only the script aggregate
        embeds moves none of them, and then the consumer closure, however wide, is work the build never does.
        Deciding from the closure reparsed the whole group for every such edit (measured on Qorus: QORUS_CORE_MAIN,
        1192 sources, about six minutes for a body edit to a widely required source).

        So the coordinator compiles a stale set of one standalone component first, and the closure decides from the
        next pass.  This case is the edit that moves no contract: only the edited component is compiled.
    */
    testPlanCompilesFirstWhenNoContractMoves() {
        TmpDir tmp("qore-aot-driver-closure-");
        hash<auto> fx = closureFixture(tmp.path);
        # the compile publishes the contracts that the component had, as an edit to a body does
        writeCompiler(fx, NOTHING, "name=$(basename \"$out\" .qo)\n"
            + "for suffix in .compile-contract.stamp .aggregate-contract.stamp; do\n"
            + "    printf '%s\\n' \"$name$suffix\" > \"$out$suffix\"\n"
            + "done");
        writeBatchCompiler(fx);
        startPublished(fx);

        # One edited source, and nothing else.
        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");

        hash<auto> planned = stalePlan(fx);
        assertEq(1, planned.stale.size(), "exactly one component is stale: " + planned.output);
        assertTrue(planned.stale[0].source =~ /\/d\.qc$/, "and it is the edited one: " + planned.output);
        assertEq(fx.consumers + 1, planned.closure,
            "its consumer closure is d and everything that requires it: " + planned.output);

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertTrue(result.output.find("compiling the stale component first") >= 0,
            "the coordinator compiles the stale component before it weighs the closure: " + result.output);
        assertEq(-1, result.output.find("selecting the shared-parse batch"),
            "and does not parse the group: " + result.output);
        list<string> compiled = compiles(fx);
        assertEq(("d.qc d.qo",), compiled, "only the edited component is compiled: " + compiled.join(", "));
        assertEq((), stalePlan(fx).stale, "the group is current when the coordinator returns");
    }

    #! An edit that moves a widely followed contract still parses the group, after one compile of the edit
    /** The same fixture, with a compiler that publishes a contract derived from the source, so the edited
        component's compile moves the contract that every consumer follows: the next pass finds the closure stale,
        and the group's own parse compiles it.  The one standalone compile before it is the price of finding out.
    */
    testPlanParsesTheGroupWhenTheContractMoves() {
        TmpDir tmp("qore-aot-driver-closure-moved-");
        hash<auto> fx = closureFixture(tmp.path);
        # the compile publishes contracts other than the ones the component had, so its consumers go stale
        writeCompiler(fx);
        writeBatchCompiler(fx);
        startPublished(fx);

        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertTrue(result.output.find("compiling the stale component first") >= 0,
            "the coordinator compiles the stale component first: " + result.output);
        assertTrue(result.output.find("selecting the shared-parse batch") >= 0,
            "and parses the group once the compile has moved the contract its consumers follow: "
                + result.output);
        list<string> compiled = compiles(fx);
        assertEq("d.qc d.qo", compiled[0], "the edited component is compiled first: " + compiled.join(", "));
        assertEq(fx.names.size(), (select compiled, $1 =~ /^batch /).size(),
            "then the shared parse writes every member: " + compiled.join(", "));
        assertEq(1, (select compiled, $1 !~ /^batch /).size(),
            "and nothing else is compiled standalone: " + compiled.join(", "));
        assertEq((), stalePlan(fx).stale, "the group is current when the coordinator returns");
    }

    #! A group of singleton components: d and ten consumers that require it, all published and current
    private hash<auto> closureFixture(string dir) {
        list<string> extra = ();
        for (int i = 0; i < 10; ++i) {
            push extra, sprintf("p%02d", i);
        }
        # Every component a singleton, so nothing is routed to the shared parse for spanning several sources; the
        # decision can only come from the closure.
        hash<auto> fx = fixture(dir, NOTHING, False, extra);
        foreach string name in (extra) {
            writeDepfile(fx.qo_dir, name, "d");
        }
        fx.consumers = extra.size();
        return fx;
    }

    #! Publishes the fixture's generations so that it starts out current
    private startPublished(hash<auto> fx) {
        # A component published before the group's last shared parse is stale by definition, so the marker must not
        # be newer than any member stamp for this fixture to be able to start out current.  Writing the marker first
        # and the stamps after establishes that without waiting for anything: the comparison is strict, so the equal
        # mtimes a whole-second filesystem produces satisfy it too.
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc, "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");
    }

    #! Reads the coordinator's stale plan: its rows and its closure size.
    private hash<auto> stalePlan(hash<auto> fx) {
        hash<auto> result = runTool(("--scc-source-stale", "--rebuild-closure",
            "--batch-stamp", fx.qo_dir + "/.qcc-batch-bootstrap.stamp", fx.context));
        assertEq(0, result.rc, "--scc-source-stale: " + result.output);
        list<hash<auto>> stale = ();
        int closure = -1;
        foreach string line in (result.output.split("\n")) {
            if (!trim(line)) {
                continue;
            }
            list<string> fields = line.split("\t");
            if (fields[0] == "rebuild-closure") {
                closure = fields[1].toInt();
                continue;
            }
            assertEq(5, fields.size(),
                "a stale-plan row names its component and a representative member: "
                    + line);
            push stale, ("key": fields[1], "size": fields[2].toInt(),
                "source": fields[3], "output": fields[4]);
        }
        return ("output": result.output, "stale": stale, "closure": closure);
    }

    #! A component spanning several sources has no builder but the shared parse.
    /** The claim an object recipe carries says the group HAS a coordinator, not
        that the coordinator has already run.  Which is reached first depends on
        how the consuming project asks for the objects, and the plan can also
        have been left behind entirely: its stamp lives beside the build scripts
        while the generations it describes live beside the objects, so removing
        the object directory leaves the stamp asserting a currency that no longer
        exists.

        Reaching a stale multi-member component behind that claim used to be
        treated as a contradiction and end the build, with a message about
        strongly connected components and a recovery nobody could derive from it.
        The schedule is not this recipe's to control, and the component it was
        handed has no valid internal order and therefore no standalone builder at
        all: starting the shared parse is the answer, and refusing to only turned
        a schedule into a failure.
    */
    testScheduledRecipeStartsTheSharedParseItCannotReplace() {
        TmpDir tmp("qore-aot-driver-voidplan-");
        # a and b share a component, and nothing is published, so the recipe for
        # a finds a stale two-member component: the shape that only the shared
        # parse can compile, reached with the plan still claiming to hold.
        hash<auto> fx = fixture(tmp.path);
        writeCompiler(fx);
        writeBatchCompiler(fx);
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");

        hash<auto> component = componentFor(fx.qo_dir, "a");
        assertEq("2", component.size, "a and b share one component");

        hash<auto> result = recipe(fx, "a", component);
        assertEq(0, result.rc, "the recipe builds it: " + result.output);
        assertTrue(result.output.find("has no standalone builder") >= 0,
            "it says why the shared parse is the only builder for it: "
                + result.output);
        assertEq(-1, result.output.find("cannot be started from a single object"),
            "rather than refusing to start it: " + result.output);

        list<string> compiled = compiles(fx);
        assertEq(fx.names.size(), (select compiled, $1 =~ /^batch /).size(),
            "the whole group is rebuilt through one shared parse: "
                + compiled.join(", "));
        assertEq((), (select compiled, $1 !~ /^batch /),
            "and no member is compiled standalone: " + compiled.join(", "));

        # Recovery means the group is usable, not merely that nothing failed.
        foreach string name in (fx.names) {
            hash<auto> published = componentFor(fx.qo_dir, name);
            assertTrue(exists record(fx, published.key),
                "component " + published.key + " is published");
        }
    }

    #! A component that needs a shared parse does not need the group's.
    /** Its members are mutually dependent; every other member of the group is
        current as far as this recipe is concerned, and is preloaded rather than
        recompiled.  Before a parse could cover part of a group, one stale
        two-source component sent every source in the group through qcc again.
    */
    testScheduledRecipeParsesOnlyItsOwnComponent() {
        TmpDir tmp("qore-aot-driver-subset-");
        hash<auto> fx = fixture(tmp.path);
        writeCompiler(fx);
        writeBatchCompiler(fx);
        string subset = writeSubsetCompiler(fx);
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");

        hash<auto> component = componentFor(fx.qo_dir, "a");
        assertEq("2", component.size, "a and b share one component");

        hash<auto> result = recipe(fx, "a", component, subset);
        assertEq(0, result.rc, "the recipe builds it: " + result.output);

        list<string> compiled = compiles(fx);
        assertEq(2, (select compiled, $1 =~ /^subset /).size(),
            "only the component's own members are parsed: " + compiled.join(", "));
        assertEq((), (select compiled, $1 =~ /^batch /),
            "and the group's shared parse is not started: " + compiled.join(", "));
        assertTrue(exists record(fx, component.key),
            "the component is published from the parse of its members");
    }

    #! A partial parse never preloads an object compiled against a member it recompiles.
    /** `e` preloads `c`, and `c` was compiled against `a`.  A parse of `a` and `e` together
        would bring `a`'s previous declarations back through `c`'s object and shadow the ones
        the parse is making.  The coordinator's parse compiles `a` alone, says so, and the
        next pass compiles what is still stale -- `e`, and `c` if `a`'s contract moved.
    */
    testSubsetParseIsConvex() {
        TmpDir tmp("qore-aot-driver-convex-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False, ("e",));
        writeDepfile(fx.qo_dir, "e", "c");
        writeCompiler(fx);
        writeBatchCompiler(fx);
        string subset = writeSubsetCompiler(fx);
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc, "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");

        write(fx.src_dir + "/a.qc", isolatedSource("a") + "# edited\n");
        write(fx.src_dir + "/e.qc", isolatedSource("e") + "# edited\n");
        assertEq(2, stalePlan(fx).stale.size(), "a and e are stale together");

        hash<auto> result = plan(fx, sprintf("QORE_QCC_SUBSET_PARSE=1 QORE_QCC_SUBSET_SCRIPT=%y "
            "QORE_QCC_INCREMENTAL_BATCH_THRESHOLD=2", subset));
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertTrue(result.output.find("leaving 1 stale component(s) for the next pass") >= 0,
            "and says why it did not parse both: " + result.output);
        list<string> compiled = compiles(fx);
        assertEq("subset a.qo", compiled[0], "the first parse compiles a: " + compiled.join(", "));
        assertTrue(compiled.size() > 1 && (select compiled[1..], $1 =~ /\be\.qo$/).size() == 1,
            "and e is compiled by a later pass: " + compiled.join(", "));
        assertEq(-1, result.output.find("falling back"),
            "without falling back to the group's parse: " + result.output);
        assertEq((), stalePlan(fx).stale, "the group ends current");
    }

    #! A compile that cannot resolve its preloaded objects is not a broken source.
    /** qcc exits 78 when loading or resolving the objects preloaded for a compile fails.
        That concerns the preload set the scheduler chose, and the group's own parse
        preloads nothing, so the default path answers it with that parse -- as a failed
        partial parse already was -- instead of leaving an unrelated edit unbuildable.
        Any other failure is the compiled source's own and still fails the build at once,
        without paying for a group parse first.
    */
    testPreloadFailureFallsBackToGroupParse() {
        foreach hash<auto> scenario in ((
                {"rc": 78, "falls_back": True},
                {"rc": 1, "falls_back": False},
                )) {
            TmpDir tmp("qore-aot-driver-preload-fallback-");
            hash<auto> fx = fixture(tmp.path, NOTHING, False);
            # the first standalone compile fails before it writes anything
            writeCompiler(fx, sprintf("echo 'error: sibling .qo cross-resolution failed: test' >&2; exit %d",
                scenario.rc));
            writeBatchCompiler(fx);
            write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
            foreach string name in (fx.names) {
                write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
            }
            assertEq(0, runTool(("--scc-publish-all", fx.context)).rc, "the fixture starts fully published");
            write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");
            assertEq(1, stalePlan(fx).stale.size(), "one component is stale");

            hash<auto> result = plan(fx);
            list<string> batch = select compiles(fx), $1 =~ /^batch /;
            if (scenario.falls_back) {
                assertEq(0, result.rc, "a preload failure is answered by the group's parse: " + result.output);
                assertTrue(result.output.find("falling back to the group's own parse") >= 0,
                    "and says so: " + result.output);
                assertTrue(batch.size() > 0, "the group's parse ran: " + compiles(fx).join(", "));
                assertEq((), stalePlan(fx).stale, "the group ends current");
            } else {
                assertNeq(0, result.rc, "a failure of the compiled source fails the build: " + result.output);
                assertTrue(result.output.find("cannot build stale component") >= 0,
                    "and names the component: " + result.output);
                assertEq((), batch, "without starting the group's parse: " + compiles(fx).join(", "));
            }
        }
    }

    #! Not every group has a coordinator to have been planned by.
    /** CMake configures the shared parse and the plan target together, and only
        for a group with more than one source, but it writes the ordered claim
        into every object recipe unconditionally.  A one-source group's recipe
        therefore carries a claim about a coordinator that was never configured,
        and its component is stale exactly when it needs compiling -- the normal
        case, not a broken plan.  Escalating there would ask for a shared parse
        the group does not have; the standalone path is the only builder it has
        ever had, and reaching it is not an event worth reporting.
    */
    testScheduledRecipeBuildsAGroupWithoutASharedParse() {
        TmpDir tmp("qore-aot-driver-nogroupbatch-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeCompiler(fx);
        # Deliberately no batch script: this is how a one-source group is
        # configured.
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        assertFalse(is_file(fx.qo_dir + "/qcc-batch.sh"),
            "the group has no shared parse");

        hash<auto> component = componentFor(fx.qo_dir, "d");
        assertEq("1", component.size, "d is a singleton component");

        hash<auto> result = recipe(fx, "d", component);
        assertEq(0, result.rc, "the recipe builds it: " + result.output);
        assertEq(-1, result.output.find("shared parse"),
            "a group with no shared parse does not reach for one: " + result.output);
        assertEq(("d.qc d.qo",), compiles(fx),
            "the component is compiled on the standalone path");
        assertTrue(exists record(fx, component.key), "and published");
    }

    #! A pass compiles its stale set; the consumers it invalidates are the next pass.
    /** A component's generation names its predecessors' published compile
        contracts, so compiling one leaves its consumers stale -- an invalidation
        reaches the closure one dependency level per pass.  Capping the walk at
        two passes threw a converging plan away and reparsed the whole group,
        which on a large tree is the difference between compiling the closure and
        compiling everything.

        The fixture is a chain: a <- c <- e <- f.  Editing a makes exactly one
        component stale, and each pass makes exactly the next link stale.  The
        closure stays well under the escalation floor throughout, so nothing but
        the pass count can send this to the shared parse.
    */
    testCascadingInvalidationIsWalkedToConvergence() {
        TmpDir tmp("qore-aot-driver-cascade-");
        # Singletons only: a component spanning several sources routes to the
        # shared parse whatever the walk does, which would prove nothing here.
        hash<auto> fx = fixture(tmp.path, NOTHING, False, ("e", "f"));
        writeDepfile(fx.qo_dir, "c", "a");
        writeDepfile(fx.qo_dir, "e", "c");
        writeDepfile(fx.qo_dir, "f", "e");
        writeCompiler(fx);

        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");

        write(fx.src_dir + "/a.qc", isolatedSource("a") + "# edited\n");

        hash<auto> planned = stalePlan(fx);
        assertEq(1, planned.stale.size(),
            "one edited source leaves one component stale: " + planned.output);
        assertEq(4, planned.closure,
            "and a rebuild of it reaches the whole chain: " + planned.output);

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator converges: " + result.output);
        assertEq(-1, result.output.find("selecting the shared-parse batch"),
            "without ever reaching for the group's own parse: " + result.output);
        assertEq((), stalePlan(fx).stale, "and leaves the group current");

        # Every link compiled, each exactly once, in dependency order: the walk
        # follows the chain rather than rebuilding the closure over and over.
        list<string> built = map $1.split(" ")[0], compiles(fx);
        assertEq(("a.qc", "c.qc", "e.qc", "f.qc"), built,
            "the walk follows the chain once: " + built.join(", "));
    }

    #! Repetition is a reported failure, not a strategy.
    /** Walking a closure is progress because each pass compiles a set the
        previous pass did not.  A pass that leaves stale exactly the set it just
        compiled has made none, and no further pass will: the group's own parse
        is the answer to that, and the coordinator has to say so rather than lap.
    */
    testAPassThatChangesNothingEscalates() {
        TmpDir tmp("qore-aot-driver-nonconvergent-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeDepfile(fx.qo_dir, "c", "a");
        # Only c's compile does this: it emits a complete, publishable object
        # whose stamp predates the group's last shared parse, which is what "this
        # was built before the current generation" means -- so compiling c never
        # makes c current.  a settles on its first compile, so the walk's stale
        # set is exactly {c} from the second pass on.
        writeCompiler(fx, NOTHING,
            "case \"$(basename \"$src\")\" in c.qc) "
            + TestFileTime::touch_command(2000-01-01T00:00:00Z) + " \"$out.stamp\" ;; esac");
        # The escalation is a real whole-group parse, so this fixture needs one
        # that works rather than the stand-in plan() installs.
        writeBatchCompiler(fx);

        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");

        write(fx.src_dir + "/a.qc", isolatedSource("a") + "# edited\n");

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator still finishes: " + result.output);
        assertTrue(result.output.find("is not converging") >= 0,
            "and says the walk stopped moving: " + result.output);
        assertTrue(result.output.find("selecting the shared-parse batch") >= 0,
            "before falling back to the group's own parse: " + result.output);
        assertEq((), stalePlan(fx).stale, "which leaves the group current");
    }

    #! A compile's own new edges are part of what it publishes.
    /** The whole-group parse and a standalone compile of the same source record
        different contract edges: the group's parse resolves some references inside
        its own parse, and a standalone compile resolves them against preloaded
        objects and records a contract edge to each one it used.  So the first
        standalone compile after a group parse can record an edge to a provider that
        the group's depfile never named -- here c's compile adds d, which is current
        and is not rebuilt.

        The pass publishes against the graph it froze, which did not have that edge.
        A record computed from that graph alone omits the new prerequisite, the next
        freeze reads the edge from c's depfile, and c is stale again right after it
        was built: the pass leaves exactly what it compiled, the coordinator calls the
        plan non-convergent, and every incremental build of the group ends in the
        group's own parse.  Seen on Qorus as three edited sources costing a 13-minute
        rebuild of 950 objects.
    */
    testACompileThatDiscoversAnEdgeConverges() {
        TmpDir tmp("qore-aot-driver-discovered-edge-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        # Only c's compile records the extra edge, and it records it every time, as
        # a standalone compile of that source would.
        writeCompiler(fx, NOTHING,
            "case \"$(basename \"$src\")\" in c.qc) "
            + "printf '%s: %s %s %s\\n' \"$out.stamp\" \"$src\" "
            + sprintf("%y %y", fx.qo_dir + "/a.qo.compile-contract.stamp",
                fx.qo_dir + "/d.qo.compile-contract.stamp")
            + " > \"$out.d\" ;; esac");
        # The escalation would be a whole-group parse; this one works, so a
        # regression shows up as the assertions below rather than as a failed build.
        writeBatchCompiler(fx);

        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");
        string before = graphGeneration(fx);

        write(fx.src_dir + "/c.qc", isolatedSource("c") + "# edited\n");
        hash<auto> planned = stalePlan(fx);
        assertEq(1, planned.stale.size(), "one edited source: " + planned.output);
        assertEq(fx.src_dir + "/c.qc", planned.stale[0].source,
            "and it is c: " + planned.output);

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertEq(-1, result.output.find("is not converging"),
            "the pass that compiled c does not leave c stale: " + result.output);
        assertEq(-1, result.output.find("selecting the shared-parse batch"),
            "and the group's own parse is never reached: " + result.output);
        assertEq(("c.qc c.qo",), compiles(fx), "c is compiled once, alone");
        assertEq((), stalePlan(fx).stale, "and the group is current");

        # The edge really is new, so the record could not have come from the graph
        # the pass was planned against.
        string after = graphGeneration(fx);
        assertTrue(before != after, "c's compile added a dependency-graph edge");
        hash<auto> component = componentFor(fx.qo_dir, "c");
        hash<auto> committed = record(fx, component.key);
        assertEq(after, committed.graph_generation,
            "c's record names the graph its own depfile produced");
        list<string> prerequisites = sort(map basename($1.provides[0].output),
            committed.manifest.prerequisites);
        assertEq(("a.qo", "d.qo"), prerequisites,
            "and lists the provider c's compile discovered as a prerequisite");

        # And a build with nothing changed compiles nothing.
        hash<auto> again = plan(fx);
        assertEq(0, again.rc, "the next build succeeds: " + again.output);
        assertEq(1, compiles(fx).size(), "and compiles nothing: " + again.output);
    }

    #! A discovered edge that changes the decomposition is not hidden by the record.
    /** Publishing c's own new edges must not describe a component the frozen graph
        does not have.  When c's compile records an edge to d and d already consumes
        c, the two become one strongly connected component that only the shared
        parse can build; c's publication keeps the frozen graph's record, and the
        next pass finds the merged component stale and parses it.
    */
    testACompileThatClosesACycleIsRebuiltTogether() {
        TmpDir tmp("qore-aot-driver-discovered-cycle-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeDepfile(fx.qo_dir, "d", "c");
        writeCompiler(fx, NOTHING,
            "case \"$(basename \"$src\")\" in c.qc) "
            + "printf '%s: %s %s %s\\n' \"$out.stamp\" \"$src\" "
            + sprintf("%y %y", fx.qo_dir + "/a.qo.compile-contract.stamp",
                fx.qo_dir + "/d.qo.compile-contract.stamp")
            + " > \"$out.d\" ;; esac");
        writeBatchCompiler(fx);

        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");
        string frozen_key = componentFor(fx.qo_dir, "c").key;

        write(fx.src_dir + "/c.qc", isolatedSource("c") + "# edited\n");
        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        hash<auto> merged = componentFor(fx.qo_dir, "c");
        assertEq("2", merged.size, "c's compile merged c and d: " + result.output);
        *hash<auto> standalone = record(fx, frozen_key);
        assertTrue(exists standalone, "c's standalone compile was published");
        assertEq(1, standalone.manifest.prerequisites.size(),
            "against the component the frozen graph had, whose only prerequisite is a");
        assertTrue(result.output.find("selecting the shared-parse batch") >= 0,
            "the merged component is built by the group's parse: " + result.output);
        assertEq((), stalePlan(fx).stale, "and the group is current");
    }

    #! The build tool watches the group's external inputs through one depfile the coordinator writes.
    /** The rule names the stamp the depfile belongs to and every input from outside the group that a
        member's depfile records -- once, however many members record it -- and nothing the group
        accounts for by content: its sources, digests and sibling artifacts.  A path is escaped the way
        make and CMake read a prerequisite, and the file is rewritten only when the set changes,
        because every rewrite is one more consolidation for the build tool.
    */
    testCoordinatorRecordsExternalInputs() {
        TmpDir tmp("qore-aot-driver-external-inputs-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        string external_dir = tmp.path + "/outside the group";
        mkdir(external_dir);
        string module = external_dir + "/Shared$Module.qm";
        string stub = tmp.path + "/stubs.qc";
        write(module, "module\n");
        write(stub, "stub\n");
        writeCompiler(fx);
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        # a and c read the module, d reads the stub; c also names a sibling and its own source
        list<list<auto>> depfile_lines = (
            ("a", (module,)),
            ("c", (module, fx.qo_dir + "/a.qo.compile-contract.stamp")),
            ("d", (stub,)),
        );
        foreach list<auto> entry in (depfile_lines) {
            list<string> deps = (fx.src_dir + "/" + entry[0] + ".qc",) + entry[1];
            write(fx.qo_dir + "/" + entry[0] + ".qo.d",
                fx.qo_dir + "/" + entry[0] + ".qo.stamp:"
                + join("", (map " \\\n    " + replace($1, " ", "\\ "), deps)) + "\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");

        string stamp = fx.qo_dir + "/.qcc-scc/.qcc-external-inputs.stamp";
        string env = sprintf("QORE_QCC_EXTERNAL_INPUTS_STAMP=%y", stamp);
        hash<auto> result = plan(fx, env);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertEq((), compiles(fx), "with nothing to compile");
        string depfile = read(stamp + ".d");
        string escaped_module = replace(replace(module, "$", "$$"), " ", "\\ ");
        assertEq(stamp + ": \\\n    " + escaped_module + " \\\n    " + stub + "\n", depfile,
            "one rule naming each external input once, escaped, and nothing the group covers");

        # our own reader agrees on what the escaped paths name
        hash<auto> unescaped = runTool(("--scc-external-inputs", tmp.path + "/again",
            fx.context));
        assertEq(0, unescaped.rc, "the helper runs on its own: " + unescaped.output);
        assertEq(replace(depfile, stamp, tmp.path + "/again"), read(tmp.path + "/again.d"),
            "and writes the same rule for another stamp");

        # an unchanged set leaves the file alone
        date written = hstat(stamp + ".d").mtime;
        hash<auto> again = plan(fx, env);
        assertEq(0, again.rc, "the next plan succeeds: " + again.output);
        assertEq(written, hstat(stamp + ".d").mtime,
            "and does not rewrite an unchanged external-input set");

        # a member that stops reading the module removes it from the set
        foreach string name in (("a", "c")) {
            writeDepfile(fx.qo_dir, name, ());
        }
        hash<auto> dropped = plan(fx, env);
        assertEq(0, dropped.rc, "the plan after the change succeeds: " + dropped.output);
        assertEq(stamp + ": \\\n    " + stub + "\n", read(stamp + ".d"),
            "an input no member reads any more leaves the set");

        # a group configured without the stamp is left as it was
        remove_file(stamp + ".d");
        hash<auto> unconfigured = plan(fx);
        assertEq(0, unconfigured.rc, "a plan without the stamp succeeds: " + unconfigured.output);
        assertFalse(is_file(stamp + ".d"), "and writes no depfile");
    }

    #! The closure is compared against whatever serves the band below it.
    /** With a partial parse the band below the whole-group parse is ONE parse
        over the stale set, so the group's own parse is worth reaching for only
        when the closure really is most of the group.  Without one it is a walk
        of standalone compiles, one component at a time, each preloading the
        whole group, and the group's own parse -- one parse, at the build tool's
        parallelism -- overtakes it far earlier.  A single floor for both cases
        was calibrated for the parse that is off by default: on Qorus it put the
        floor at 410 components while thirteen widely required sources sat at
        closures of 408 and 409.

        The fixture puts one closure between the two floors and asks each
        configuration what it does with it.
    */
    testEscalationFloorFollowsThePartialParse() {
        TmpDir tmp("qore-aot-driver-floor-");
        # Large enough that the percentages, not the absolute minimum of 8,
        # decide: 5% of 184 is 10 and 50% is 92, so a closure of 31 falls
        # between them.
        list<string> extra = ();
        for (int i = 0; i < 180; ++i) {
            push extra, sprintf("p%03d", i);
        }
        hash<auto> fx = fixture(tmp.path, NOTHING, False, extra);
        # 30 consumers of d, and 150 components that depend on nothing.
        for (int i = 0; i < 30; ++i) {
            writeDepfile(fx.qo_dir, extra[i], "d");
        }
        writeCompiler(fx);
        writeBatchCompiler(fx);
        string subset = writeSubsetCompiler(fx);

        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");
        foreach string name in (fx.names) {
            write(fx.qo_dir + "/" + name + ".qo.stamp", "stamp\n");
        }
        assertEq(0, runTool(("--scc-publish-all", fx.context)).rc,
            "the fixture starts fully published");
        assertEq((), stalePlan(fx).stale, "and fully current");

        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");
        hash<auto> planned = stalePlan(fx);
        assertEq(31, planned.closure,
            "the edit reaches d and its thirty consumers: " + planned.output);
        assertEq(184, fx.names.size(), "out of a group of 184 components");

        # No partial parse: the band below is the serial walk, so 31 of 184 is
        # already the group's parse.
        hash<auto> without = plan(fx);
        assertEq(0, without.rc, "the coordinator succeeds: " + without.output);
        assertTrue(without.output.find("selecting the shared-parse batch") >= 0,
            "and a closure over 5% selects the group's own parse when the walk "
            "is what it would otherwise do: " + without.output);

        # Same closure, same group, with a partial parse configured: the band
        # below is one parse over the stale set, and 31 of 184 is nowhere near
        # enough to reparse the group instead.
        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited again\n");
        assertEq(1, stalePlan(fx).stale.size(), "one component is stale again");
        hash<auto> with = plan(fx, sprintf("QORE_QCC_SUBSET_PARSE=1 "
            "QORE_QCC_SUBSET_SCRIPT=%y", subset));
        assertEq(0, with.rc, "the coordinator succeeds: " + with.output);
        assertEq(-1, with.output.find("selecting the shared-parse batch"),
            "and the same closure does not reach the group's own parse: "
                + with.output);
        assertEq((), stalePlan(fx).stale, "either way the group ends current");
    }

    /** The reported failure needed concurrency to become visible, so the fix is
        held to it: eighteen workers resolve identity, take locks, select
        preloads, compile and publish simultaneously, and one of them rewrites
        its own depfile in the middle of it -- the mutation that renumbered the
        decomposition under everybody else.

        Nothing here waits on a timer.  The workers are started together and
        joined, so the check is deterministic rather than a sampled race.

        Every worker is held to its own exit status and its own log, and both are
        reported for every worker that fails: a concurrent failure that is only
        visible as a missing generation record cannot be told apart from any of
        the other ways one recipe can fail.
    */
    testConcurrentRecipesPublishOneGeneration() {
        TmpDir tmp("qore-aot-driver-parallel-");
        list<string> extra = ();
        for (int i = 0; i < 14; ++i) {
            push extra, sprintf("p%02d", i);
        }
        # Every component a singleton, so all of them are eligible to run at
        # once; the a<->b cycle would otherwise be one unit of work.
        hash<auto> fx = fixture(tmp.path, NOTHING, False, extra);
        # c is the only component with a predecessor, so dropping its contract
        # edge is a real change to the live graph.  c's compile does it, as a real
        # compile rewrites its own depfile: nothing else writes a member's depfile.
        writeCompiler(fx, NOTHING,
            "case \"$(basename \"$src\")\" in c.qc) printf '%s' " + sprintf("%y",
            fx.qo_dir + "/c.qo.stamp: " + fx.src_dir + "/c.qc\n") + " > "
            + sprintf("%y", fx.qo_dir + "/c.qo.d") + " ;; esac");
        write(fx.qo_dir + "/.qcc-batch-bootstrap.stamp", "bootstrapped\n");

        hash<auto> frozen = runTool(("--scc-freeze-graph",
            fx.context + ".graph-snapshot.json", fx.context));
        assertEq(0, frozen.rc, "the graph freezes: " + frozen.output);

        # Resolve every component's identity from the frozen graph first, the
        # way the coordinator hands work out, then start the workers together.
        hash<string, hash<auto>> components = {};
        foreach string name in (fx.names) {
            components{name} = componentFor(fx.qo_dir, name);
        }
        list<string> workers = ();
        foreach string name in (fx.names) {
            # Every worker's status is written where the test can read it. `wait`
            # with no operands reports success whatever its children did, so a
            # status taken from it says nothing at all: a worker that fails -- or
            # is killed -- has to be visible as itself, and named.
            push workers, sprintf("{ %s; echo \"rc=$?\" > %y; } > %y 2>&1 &",
                driveCommand(fx, name, components{name},
                    fx.context + ".graph-snapshot.json"),
                fx.qo_dir + "/" + name + ".worker.rc",
                fx.qo_dir + "/" + name + ".worker.log");
        }
        backquote(join("\n", workers) + "\nwait");

        assertEq(fx.names.size(), components.size(),
            "each source has its own component");
        assertEq(sort((map $1 + ".qc " + $1 + ".qo", fx.names)), sort(compiles(fx)),
            "every component is compiled exactly once");

        # Failures are collected rather than asserted per worker, because the
        # first one to fail is not necessarily the only one, and knowing whether
        # one worker or all of them failed is most of the diagnosis.
        list<string> failed = ();
        list<string> unpublished = ();
        string generation = trim(frozen.output);
        # The mutation has to have actually happened, or the run above proves
        # nothing: the live graph must now differ from the one every worker
        # planned against, and only the next freeze may adopt it.
        hash<auto> live = runTool(("--scc-graph-generation", fx.context));
        assertEq(0, live.rc, "the live graph is readable");
        assertNeq(generation, trim(live.output),
            "a worker really did move the graph while the others were running");
        foreach string name in (fx.names) {
            string log = read(fx.qo_dir + "/" + name + ".worker.log");
            if (trim(read(fx.qo_dir + "/" + name + ".worker.rc")) != "rc=0") {
                push failed, name;
            }
            assertEq(-1, log.find("moved"), name + " reports no moved sources: " + log);
            assertEq(-1, log.find("rebuilding"), name + " needs no rebuild: " + log);
            assertEq(-1, log.find("dependency graph"),
                name + " sees no graph transition: " + log);
            *hash<auto> committed = record(fx, components{name}.key);
            if (!exists committed) {
                push unpublished, name;
                continue;
            }
            # c's record describes what c's own compile depended on, and c's
            # depfile is the only one that moved.
            assertEq(name == "c" ? trim(live.output) : generation,
                committed.graph_generation,
                name + " is published against the frozen graph and its own depfile");
        }
        assertEq((), failed,
            "every concurrent worker exits successfully" + workerReport(fx, failed));
        assertEq((), unpublished,
            "every component publishes a generation record"
                + workerReport(fx, unpublished));
    }

    #! A lock file left behind by a dead builder is not an obstacle.
    /** The component lock used to be a hard link, which outlives the process that
        made it: a builder killed mid-compile left one behind, and every later
        builder had to decide whether it was abandoned -- read the owner pid out of
        the record, ask whether it was alive, and compare-and-remove if it was not.
        That reclaim could not be made exclusive, so two waiters behind one
        abandoned lock both removed it, and the loser of that race unlinked a path
        that was already gone; busybox reports that, and the driver runs under
        \c "set -e", so a whole component went unbuilt with nothing in the log but
        an `rm` diagnostic -- on musl hosts only.

        The lock is now an fcntl lock, which the kernel releases when its holder
        exits however it exits.  There is no abandoned state to detect and nothing
        to reclaim, so the file a dead builder leaves behind carries no ownership at
        all -- which is what this asserts, using a record in exactly the shape the
        old protocol published.

        The file itself must SURVIVE the build.  An fcntl lock belongs to the open
        file description rather than to the path, so a builder that unlinked it
        while another held it would let the next waiter create a fresh inode and
        enter the critical section alongside the holder.
    */
    testAbandonedLockDoesNotWedgeTheBuild() {
        TmpDir tmp("qore-aot-driver-abandoned-lock-");
        hash<auto> fx = fixture(tmp.path);
        writeCompiler(fx);

        hash<auto> component = componentFor(fx.qo_dir, "d");
        string lock = fx.qo_dir + "/.qcc-scc/" + component.key + ".lock";
        mkdir(fx.qo_dir + "/.qcc-scc", 0777, True);
        # The record the previous protocol published, naming a pid that cannot be
        # running.  Nothing reads it any more; that is the point.
        assertNeq(0, system("kill -0 " + DeadPid + " 2>/dev/null"),
            sprintf("pid %d names no process", DeadPid));
        write(lock, sprintf("%d abandoned\n", DeadPid));

        hash<auto> result = drive(fx, "d", component);

        assertEq(0, result.rc,
            "a lock left by a dead builder does not block the build: " + result.output);
        assertEq(("d.qc d.qo",), compiles(fx),
            "the component is compiled exactly once");
        *hash<auto> published = record(fx, component.key);
        assertTrue(exists published, "the component's generation record is published");
        assertEq(component.key, published.scc, "the record names the component");
        assertTrue(is_file(lock),
            "the lock file survives the build: unlinking it would let the next "
            "waiter create a new inode and enter the critical section alongside "
            "a holder");
    }

    #! The hand-off has exactly one recipient, and only one caller has it.
    /** qore-qo-batch-bootstrap answers a partly stale group by handing the stale
        set to the group coordinator: it touches the current members' stamps,
        leaves the stale ones older than the ordering token, compiles nothing and
        exits 0.  That is right for the CMake bootstrap recipe, which is
        scheduled BEFORE the coordinator.

        It is wrong for every caller that reached the bootstrap by asking for the
        group's own parse, because those callers read a successful exit as proof
        that the parse ran and there is no coordinator downstream of them to
        receive anything.  This is the object recipe for a component that spans
        several sources: such a component has no standalone builder at all, so a
        hand-off leaves the recipe exiting 0 with its object not compiled and its
        component not published -- a silent no-build.
    */
    testTheGroupParseIsNotAnsweredWithAHandOff() {
        TmpDir tmp("qore-aot-driver-forced-parse-");
        # a and b are mutually dependent, so {a,b} is one component spanning two
        # sources; c and d are singletons that stay current.
        hash<auto> fx = fixture(tmp.path);
        writeCompiler(fx);
        writeBatchCompiler(fx);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");
        assertEq((), stalePlan(fx).stale, "the group starts current");

        hash<auto> component = componentFor(fx.qo_dir, "a");
        assertEq(2, component.size.toInt(), "{a,b} spans two sources");
        # One component stale in a group of three: the shape that reads as
        # "partly stale" and used to be answered with the hand-off.
        unlink(fx.qo_dir + "/.qcc-scc/" + component.key + ".generation.json");
        assertEq(1, stalePlan(fx).stale.size(), "exactly one component is stale");

        int before = compiles(fx).size();
        hash<auto> result = recipe(fx, "a", component);
        assertEq(0, result.rc, "the scheduled recipe succeeds: " + result.output);
        assertTrue(result.output.find("one shared parse") >= 0,
            "the recipe reaches the parse it cannot replace: " + result.output);
        assertTrue(compiles(fx).size() > before,
            "the recipe compiles rather than returning success having done "
            "nothing: " + compiles(fx).join(", "));
        assertTrue(exists record(fx, component.key),
            "and publishes the component it was asked for");
        assertEq((), stalePlan(fx).stale,
            "which leaves nothing stale: " + stalePlan(fx).output);
    }

    #! A stand-in lock helper that reports the group lock as contended.
    /** The condition is ordinary in a parallel build and cannot be produced by
        one process: CMake's Makefile generator duplicates the bootstrap recipe
        into every independent target that depends on the group's stamp, and an
        object recipe for a component spanning several sources takes the same
        lock, so the coordinator's escalation regularly waits behind one of them.
        What reaches the bootstrap from that is one bit -- the lock helper's
        contention result -- and this supplies it while taking the real lock, so
        the bootstrap runs its critical section exactly as it does in a build.
    */
    private string writeContendedLockHelper(hash<auto> fx) {
        string path = fx.qo_dir + "/contended-lock.q";
        write(path,
            "#!/usr/bin/env qore\n"
            "%modern\n"
            "%exec-class ContendedLock\n"
            "class ContendedLock {\n"
            "    constructor() {\n"
            "        string lock_file = shift ARGV;\n"
            "        File f();\n"
            "        f.open2(lock_file, O_CREAT | O_RDWR, 0644);\n"
            "        f.lockBlocking(F_WRLCK);\n"
            "        setenv(\"QORE_QO_LOCK_WAITED\", \"1\");\n"
            "        list<string> quoted = ();\n"
            "        foreach string arg in (ARGV) {\n"
            "            push quoted, \"'\" + replace(arg, \"'\", \"'\\\\''\") + \"'\";\n"
            "        }\n"
            "        exit(system(quoted.join(\" \")));\n"
            "    }\n"
            "}\n");
        chmod(path, 0755);
        return path;
    }

    #! The coordinator decides from the closure; the bootstrap must not re-decide.
    /** The coordinator selects the group's own parse from the rebuild CLOSURE,
        which is the work the build ends up doing.  The bootstrap's re-check --
        which a follower that waited for the group lock performs, because the
        holder it waited behind may have published what it came to do -- weighs
        the STALE SET instead, and a small stale set in a large group reads as
        "partly stale".

        Answering that with the hand-off returns success having compiled nothing
        to the very coordinator the set was handed to.  The coordinator then
        verifies, finds the components it asked to have parsed still stale, and
        fails the build -- naming no source, no symbol and no line, on a tree
        that builds on the next attempt.  Only a caller that has to wait for the
        lock can reach it, which is what made it an intermittent hard failure of
        a parallel build.
    */
    testEscalationBehindAContendedLockParsesTheGroup() {
        TmpDir tmp("qore-aot-driver-contended-escalation-");
        list<string> extra = ();
        for (int i = 0; i < 10; ++i) {
            push extra, sprintf("p%02d", i);
        }
        # Every component a singleton, and ten of them require d: editing d
        # leaves ONE component stale whose rebuild closure is eleven.  That is
        # the shape the two decisions disagree about -- broad by closure, partial
        # by stale set.
        hash<auto> fx = fixture(tmp.path, NOTHING, False, extra);
        foreach string name in (extra) {
            writeDepfile(fx.qo_dir, name, "d");
        }
        # the compile publishes contracts derived from the source, so the edit moves the contract that every
        # consumer of d follows, and the coordinator escalates once it has compiled d
        writeCompiler(fx, NOTHING, MovingContracts);
        writeBatchCompiler(fx);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");
        assertEq((), stalePlan(fx).stale, "the group starts current");

        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");
        hash<auto> planned = stalePlan(fx);
        assertEq(1, planned.stale.size(),
            "one component is stale: " + planned.output);
        assertEq(extra.size() + 1, planned.closure,
            "and its rebuild closure is the group minus the untouched ones: "
                + planned.output);

        int before = compiles(fx).size();
        hash<auto> result = plan(fx,
            sprintf("QORE_QCC_LOCK_HELPER=%y", writeContendedLockHelper(fx)));
        assertEq(0, result.rc,
            "the coordinator succeeds behind a contended lock: " + result.output);
        assertTrue(result.output.find("selecting the shared-parse batch") >= 0,
            "it still selects the group's parse: " + result.output);
        assertTrue(result.output.find("one shared parse") >= 0,
            "and the bootstrap runs it rather than handing the set back: "
                + result.output);
        assertEq(-1, result.output.find("left stale components"),
            "so the post-condition is not reported against a parse that never "
            "ran: " + result.output);
        # d is compiled once on its own, which moves the contract its consumers follow, then the group is parsed
        assertEq(fx.names.size() + 1, compiles(fx).size() - before,
            "the edited component is compiled, then the group is parsed once, writing every member: "
                + compiles(fx).join(", "));
        assertEq((), stalePlan(fx).stale, "and nothing is left stale");
        assertTrue(is_file(fx.qo_dir + "/.qcc-incremental-plan.stamp"),
            "the plan publishes its barrier");
    }

    #! A post-condition that reports no component cannot be triaged.
    /** "left stale components" named nothing at all -- no component, no source,
        no line -- so it could not be told apart from a parse or resolution error
        without reconstructing the plan by hand.  What the coordinator holds at
        that point is the stale plan it has just read, and the component key is
        what every other helper in this build addresses a component by.

        The condition itself is reached only when something moves between the
        group's parse and the verification of it, so it is provoked that way: a
        wrapper around the bootstrap invalidates one component after the parse
        has published the group, which is what a concurrent builder does to a
        tree this coordinator has already verified.
    */
    testAnUnconvergedPlanNamesTheStaleComponents() {
        TmpDir tmp("qore-aot-driver-stale-report-");
        list<string> extra = ();
        for (int i = 0; i < 10; ++i) {
            push extra, sprintf("p%02d", i);
        }
        hash<auto> fx = fixture(tmp.path, NOTHING, False, extra);
        foreach string name in (extra) {
            writeDepfile(fx.qo_dir, name, "d");
        }
        # the compile publishes contracts derived from the source, so the edit moves the contract that every
        # consumer of d follows, and the coordinator escalates once it has compiled d
        writeCompiler(fx, NOTHING, MovingContracts);
        writeBatchCompiler(fx);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");

        write(fx.src_dir + "/d.qc", isolatedSource("d") + "# edited\n");
        hash<auto> stale = stalePlan(fx);
        assertEq(1, stale.stale.size(), "one component is stale: " + stale.output);
        string key = stale.stale[0].key;

        string wrapper = fx.qo_dir + "/bootstrap-then-invalidate.sh";
        write(wrapper, "#!/bin/sh\nset -e\n"
            + sprintf("%y \"$@\"\n", tools_dir + DirSep + "qore-qo-batch-bootstrap")
            + sprintf("rm -f %y\n",
                fx.qo_dir + "/.qcc-scc/" + key + ".generation.json"));
        chmod(wrapper, 0755);

        hash<auto> result = plan(fx, NOTHING, wrapper);
        assertEq(1, result.rc, "the plan fails: " + result.output);
        assertTrue(result.output.find("left 1 stale component(s)") >= 0,
            "the count is reported: " + result.output);
        assertTrue(result.output.find(key) >= 0,
            "the component is named: " + result.output);
        assertTrue(result.output.find("d.qc") >= 0,
            "and located by one of its sources: " + result.output);
    }

    #! An adopt must not be observable half-done.
    /** Currency treats a member whose stamp is older than the group's ordering
        token as belonging to a previous bootstrap.  A run that adopts a tree it
        found current advances that token and then touches every member stamp, so
        between the two it publishes a group in which every member it has not
        reached yet reads as stale -- which is indistinguishable, to every reader,
        from the hand-off that deliberately encodes a stale set exactly that way.

        The readers are not hypothetical.  CMake's Makefile generator duplicates
        the bootstrap recipe into every independent target that depends on the
        group's stamp, so a copy of it adopts the tree while the coordinator is
        verifying a parse it has just completed; the coordinator then reports
        components stale that the parse left current, and fails the build.

        This measures the window rather than racing it: a stand-in `touch` reads
        the group's currency immediately before each of the adopt's own touches,
        which is exactly what a concurrent reader would have seen at that
        instant.  None of those reads may report a stale component.
    */
    testAdoptingACurrentTreeIsNeverTorn() {
        TmpDir tmp("qore-aot-driver-adopt-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeCompiler(fx);
        assertEq(0, plan(fx).rc, "the coordinator brings the group current");
        assertEq((), stalePlan(fx).stale, "the group starts current");

        string bin = fx.qo_dir + "/shim";
        mkdir(bin, 0777, True);
        string real_touch = trim(backquote("command -v touch"));
        assertTrue(is_file(real_touch), "the real touch is found: " + real_touch);
        string reads = fx.qo_dir + "/currency-reads";
        mkdir(reads, 0777, True);
        write(bin + "/touch",
            "#!/bin/sh\n"
            + sprintf("n=$(ls %y | wc -l)\n", reads)
            + sprintf("%y %y --scc-source-stale --batch-stamp %y %y "
                "> \"%s/$n\" 2>&1 || :\n",
                qore_bin, source_order_tool,
                fx.qo_dir + "/.qcc-batch-bootstrap.stamp", fx.context, reads)
            + sprintf("exec %y \"$@\"\n", real_touch));
        chmod(bin + "/touch", 0755);

        hash<auto> result = bootstrap(fx,
            sprintf("PATH=%y", bin + ":" + ENV.PATH));
        assertEq(0, result.rc, "the bootstrap adopts the tree: " + result.output);
        assertEq(-1, result.output.find("one shared parse"),
            "without parsing anything: " + result.output);

        list<string> observed = sort(glob(reads + "/*") ?? ());
        assertTrue(observed.size() > 1,
            "the adopt touched more than one path, so there is a window to "
            "measure: " + observed.size());
        list<string> torn = ();
        foreach string path in (observed) {
            if (trim(read(path))) {
                push torn, basename(path) + ": " + trim(read(path));
            }
        }
        assertEq((), torn,
            "no reader of the group sees a stale component while it is adopted:\n"
                + torn.join("\n"));
        assertEq((), stalePlan(fx).stale, "and the adopted tree is current");
    }

    #! Everything the named workers know about why they failed.
    /** A driver that fails after its compile succeeded says why in its own log:
        publication refuses with a diagnostic naming the condition, and a worker
        that is killed outright leaves nothing but its exit status.  A run that
        reports neither can only say that a generation record is missing, which
        is the symptom shared by every one of those causes -- so the report
        carries the status, the log, and which records the group did publish.
    */
    private string workerReport(hash<auto> fx, list<string> names) {
        if (!names) {
            return "";
        }
        string report = "";
        foreach string name in (names) {
            report += sprintf("\n--- %s (%s) ---\n%s", name,
                trim(read(fx.qo_dir + "/" + name + ".worker.rc")),
                read(fx.qo_dir + "/" + name + ".worker.log"));
        }
        # glob() answers NOTHING rather than an empty list when the directory does
        # not exist, which is exactly the case a report is wanted for
        list<string> records = map basename($1),
            (glob(fx.qo_dir + "/.qcc-scc/*.generation.json") ?? ());
        return report + sprintf("--- published records (%d) ---\n%s\n",
            records.size(), join("\n", sort(records)));
    }

    #! The shell command for one scheduled recipe, without running it.
    private string driveCommand(hash<auto> fx, string name, hash<auto> component,
            string snapshot) {
        string qo_dir = fx.qo_dir;
        return sprintf(
            "QORE_QCC_PLANNED_STALE=1 QORE_QCC_COMPONENT_INDEX=%y "
            "QORE_QCC_COMPONENT_KEY=%y QORE_QCC_COMPONENT_SIZE=%y "
            "QORE_QCC_COMPONENT_LOCK=%y QORE_QCC_PREREQUISITES_READY=1 "
            "QORE_QCC_QORE_EXECUTABLE=%y QORE_QCC_SOURCE_ORDER_HELPER=%y "
            "QORE_QCC_GRAPH_SNAPSHOT=%y %y %y %y %y",
            component.index, component.key, component.size,
            qo_dir + "/.qcc-scc/" + component.key + ".lock",
            qore_bin, source_order_tool, snapshot, incremental_tool,
            qo_dir + "/" + name + ".qo", fx.src_dir + "/" + name + ".qc",
            qo_dir + "/qcc-single.sh");
    }

    #! The keys --scc-order-set prints for \a names, as member basenames.
    private list<string> orderSet(hash<auto> fx, list<string> names) {
        string key_file = fx.qo_dir + "/order-set.keys";
        write(key_file, join("\n", map componentFor(fx.qo_dir, $1).key, names) + "\n");
        hash<auto> result = runTool(("--scc-order-set", fx.context, key_file));
        assertEq(0, result.rc, "--scc-order-set: " + result.output);
        hash<string, string> name_of_key = map {componentFor(fx.qo_dir, $1).key: $1}, fx.names;
        list<string> order = ();
        foreach string line in (result.output.split("\n")) {
            if (trim(line)) {
                push order, name_of_key{trim(line)} ?? trim(line);
            }
        }
        return order;
    }

    #! Standalone compiles run after every listed component they preload, over any kind of edge.
    /** The stale listing is in topological order, which follows required edges only.  A component
        that preloads another listed one over a content dependency or a load requirement would read
        that provider's previous object if it were compiled first.
    */
    testOrderSetFollowsThePreload() {
        TmpDir tmp("qore-aot-driver-order-set-");
        # singletons a, b, c, d, e; c requires a
        hash<auto> fx = fixture(tmp.path, NOTHING, False, ("e",));
        string qo_dir = fx.qo_dir;
        assertEq(("a", "b", "c", "d", "e"), orderSet(fx, fx.names),
            "with no edge but c -> a the order is the topological one");

        # a folds a constant of d: a content dependency, preloaded but not ordered
        writeDepfile(qo_dir, "a", (), "d");
        assertEq(("b", "d", "a", "c", "e"), orderSet(fx, fx.names),
            "a follows the content provider it preloads, and c still follows a");
        assertEq(-1, runTool(("--scc-prerequisites", fx.context,
                componentFor(qo_dir, "a").key)).output.find("\t"),
            "the content dependency is still not a required edge");

        # b's object calls into e: a load requirement
        writeLoadRequires(qo_dir, "b", (fx.src_dir + "/e.qc",));
        assertEq(("d", "a", "c", "e", "b"), orderSet(fx, fx.names),
            "b follows the provider its load requirement names");

        # only listed components are ordered: a reaches d only through e, which is not listed
        writeDepfile(qo_dir, "a", (), "e");
        writeLoadRequires(qo_dir, "b", ());
        writeDepfile(qo_dir, "e", (), "d");
        assertEq(("b", "d", "a", "c"), orderSet(fx, ("a", "b", "c", "d")),
            "a follows d, which it preloads through the unlisted e");

        # a content cycle has no order that serves both members; it is broken in topological order
        writeDepfile(qo_dir, "a", (), "d");
        writeDepfile(qo_dir, "d", (), "a");
        writeDepfile(qo_dir, "e", ());
        # b and e are free; a, c and d all wait on each other until the cycle is broken at a, and c
        # then still waits on d, which it preloads through a
        assertEq(("b", "e", "a", "d", "c"), orderSet(fx, fx.names),
            "a cycle of content dependencies is broken at its first member in topological order");
        assertEq(("a", "c"), orderSet(fx, ("c", "a")),
            "the order does not depend on the key file's order");
    }

    #! A stale provider reached only over a content edge is compiled before its stale consumer.
    /** The shape a Qorus incremental build failed on: `QonsoleReferenceScope.qc` changed a static
        method's signature and `QorusQonsoleCore.qc` started calling the new one in the same edit.
        The consumer reached the provider only over a declaration contract -- preloaded, not
        ordered -- and was listed first, so its standalone compile preloaded the provider's previous
        object and failed to resolve the call:

          PARSE-TYPE-ERROR: no variant matching
            'QonsoleReferenceScope::runAuxiliary(string, code<auto()>, string)' can be found

        The stand-in compiler fails the same way: compiling `a` fails unless the `d.qo` it preloads
        has already been compiled.
    */
    testCoordinatorCompilesAPreloadedStaleProviderFirst() {
        TmpDir tmp("qore-aot-driver-stale-provider-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeDepfile(fx.qo_dir, "a", (), "d");
        writeCompiler(fx, NOTHING,
            "if [ \"$(basename \"$src\")\" = a.qc ] && ! grep -q '^compiled$' \"$preload_dir/d.qo\"; then "
            + "echo 'PARSE-TYPE-ERROR: a compiled against the previous d.qo' >&2; exit 1; fi");

        list<string> stale = map basename($1.source), stalePlan(fx).stale;
        assertEq(("a.qc", "b.qc", "c.qc", "d.qc"), stale,
            "the stale listing names the consumer before its content provider");

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertEq(-1, result.output.find("PARSE-TYPE-ERROR"),
            "no compile reads a stale provider: " + result.output);
        assertEq(("b.qc", "d.qc", "a.qc", "c.qc"), map $1.split(" ")[0], compiles(fx),
            "the provider is compiled first, and each component once");
        assertEq((), stalePlan(fx).stale, "and the group is current");
    }

    #! A compile that read a stale peer's previous object inside a content cycle is answered by the group's parse.
    /** No order serves both members of a content cycle: here `a` folds a constant of `d` and `d` one of `a`, both
        stale, and whichever is compiled first preloads the other's previous object.  The stand-in compiler fails
        `a` the way a changed signature did on Qorus.  That failure may be the peer's stale declarations rather
        than the source's, and only the group's own parse, which preloads nothing, can tell -- so the coordinator
        falls back to it.  A failure with no stale peer preloaded is the source's own and still fails at once.
    */
    testContentCycleFailureFallsBackToGroupParse() {
        TmpDir tmp("qore-aot-driver-content-cycle-");
        hash<auto> fx = fixture(tmp.path, NOTHING, False);
        writeDepfile(fx.qo_dir, "a", (), "d");
        writeDepfile(fx.qo_dir, "d", (), "a");
        string check_d = "if [ \"$(basename \"$src\")\" = a.qc ] && ! grep -q '^compiled$' \"$preload_dir/d.qo\"; "
            + "then echo 'PARSE-TYPE-ERROR: a compiled against the previous d.qo' >&2; exit 1; fi";
        writeCompiler(fx, NOTHING, check_d);
        writeBatchCompiler(fx);
        assertEq(("b", "a", "d", "c"), orderSet(fx, fx.names),
            "the cycle is broken at a, which is compiled before d");

        hash<auto> result = plan(fx);
        assertEq(0, result.rc, "the coordinator succeeds: " + result.output);
        assertTrue(result.output.find("falling back to the group's own parse, which preloads nothing") != -1,
            "the failure inside the cycle is answered by the group's parse: " + result.output);
        assertEq(-1, result.output.find("cannot build stale component"),
            "and is not reported as the source's own: " + result.output);
        list<string> built = compiles(fx);
        assertEq(("b.qc b.qo", "a.qc a.qo"), built.size() >= 2 ? built[0..1] : built,
            "b compiled standalone, then a failed against the previous d: " + join(", ", built));
        assertEq(4, (select built, $1 =~ /^batch /).size(), "the group's parse compiled every member");
        assertEq((), stalePlan(fx).stale, "and the group is current");

        # the same failure with no stale component left to preload is the source's own
        TmpDir tmp2("qore-aot-driver-own-failure-");
        hash<auto> fx2 = fixture(tmp2.path, NOTHING, False);
        writeCompiler(fx2, NOTHING, "if [ \"$(basename \"$src\")\" = c.qc ]; then "
            + "echo 'PARSE-EXCEPTION: c is broken' >&2; exit 1; fi");
        result = plan(fx2);
        assertEq(1, result.rc, "the coordinator fails: " + result.output);
        assertTrue(result.output.find("cannot build stale component") != -1,
            "the failure is reported as the source's own: " + result.output);
        assertEq(-1, result.output.find("falling back"), "without a group parse: " + result.output);
        assertEq(-1, result.output.find("the plan should not have needed the batch"),
            "the batch is never started: " + result.output);
    }
}
