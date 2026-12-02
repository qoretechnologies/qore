# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the SandboxTrustedPrivateAccess-<n>.qtest tests: each runs one part of them so that each part stays well
# under run_tests.sh's 300 s limit in debug builds (all 13 programs across ast/ir/jit/tiered/tiered-ir and qcc -O0/-O3
# plus testStaleModule() took >200 s even without library-hooks/testStaleModule() and >300 s with them in debug builds
# under ExecModeHarness::TraceEnv: qore#8232), and together they run every case (see addPartCase()).

#! a class that sandboxed code declares cannot use the private declarations of a class that trusted code declares
#! (qore#6843)
/** For a class declared in a Program with a sandbox manager, the private members, methods and static variables that
    a class declared by trusted code declares are as if they were \c private:internal, on any object: the static
    forms are refused at parse time, the dynamic forms (an object of the class or of the class itself through a
    variable without a type, a member name computed at run time, the conversion of the object to a hash, its keys
    and its iteration, call references and closures, reflection) at run time.  The class can still use its own
    members and the public members that it inherits, implement and override the private methods of the trusted
    class, which the trusted class calls, and call the base class's version of a method that it overrides; trusted
    code keeps its private access to the objects of the sandboxed class.  A class that sandboxed code declares with
    the name and the declarations of a trusted class has no private access to the trusted class's objects either
    (lookalike.q, and lookalike-internal.q for its private:internal declarations, qore#7036).  The private variants of
    a method and the private constructors of a trusted class are refused too, also in the class's own base-class
    constructor call (variants-ctors.q); the version of a base class of a method can be
    called only by its override (super-call.q); the members and methods that a trusted class inherits privately are
    refused (private-inheritance.q); the copy of an object of a trusted class keeps its private members private, also
    in the copy() method of a sandboxed subclass (copy.q); a private variant of a trusted class does not implement an
    abstract method of a sandboxed class, and every path that binds a call of the method refuses it in the same way,
    also once the abstract methods are resolved (abstract-impl.q, qore#7651, qore#7644).  The uses of
    the private hooks of library classes that stay allowed (overrides, private and public, a recursive call of the own
    override, the implementation of private abstract hooks, the call of the library class's version of an overridden
    method) and the call of another private method of a library class, which is refused, are in library-hooks.q; the
    public methods that library classes offer their sandboxed subclasses in place of their private members are in
    public-hooks.q.  The output of every execution mode and of qcc executables (-O0, -O3) must be the expected one.

    The refusals are the same when a module is loaded from its source in place of its AOT module, as the module
    loader does when the AOT module is out of date (\c BINARY-MODULE-SOURCE-FALLBACK): library-hooks.q runs with a
    copy of the build's AOT module of RestHandler (StaleModule) first in its module path, once current and once out
    of date (qore#7785).  The qcc executables run through ExecModeHarness::run_command(), as the other runs do, with
    its trace environment (ExecModeHarness::TraceEnv: \c QORE_JIT_SYNC_COMPILE=1 and the IR and JIT thresholds of
    1), which sets the module loader's warnings aside as environment noise, not output of the programs (see
    ExecModeHarness::ModeRunResult::loader_warnings; qore#7785).

    The programs are in \c sandbox-trusted-private-access/.
*/
class SandboxTrustedPrivateAccessBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin = TestInterpreter::qore_interpreter();
        string dir = get_script_dir() + "/sandbox-trusted-private-access";

        const NonAstModes = ("ir", "jit", "tiered");
        const CorePrograms = ("probe", "lookalike", "lookalike-internal", "variants-ctors", "super-call",
            "super-call-variant", "private-inheritance", "copy", "abstract-impl");

        #! the programs that need the sqlite3 driver, which they leave out when it cannot be loaded
        const Sqlite3Programs = ("library-hooks",);

        #! the module that the stale-module case loads from a directory of its own, and the program that uses it
        const StaleModule = "RestHandler";
        const StaleProgram = "library-hooks";

        #! the line of StaleProgram that gives its module path, which the stale-module case replaces
        const ModulePathLine = "%prepend-module-path \"${SCRIPT_DIR}/../../../../../qlib\"\n";

        #! the reason why the programs that need the sqlite3 driver are left out, if they are
        *string sqlite3_missing;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        if (part == 6 || part == 7) {
            # the driver is loaded in a child process, as library-hooks.q loads it
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(
                sprintf("%s -b -l sqlite3 -e 'exit(0);'", qore_bin));
            if (r.rc) {
                sqlite3_missing = sprintf("the sqlite3 driver cannot be loaded (%s): %y are not run",
                    trim(r.out) ?: sprintf("exit status %d", r.rc), Sqlite3Programs);
            }
        }
        # Part 1: the 9 lightweight standalone programs
        addPartCase(1, "core programs: AST interpreter prints the expected output", \testAst(), (CorePrograms,));
        addPartCase(1, "core programs: IR, JIT, tiered and IR-tier execution print the output of the AST",
            \testModes(), (CorePrograms,));
        addPartCase(1, "core programs: qcc executables print the output of the AST", \testCompiled(), (CorePrograms,));

        # Part 2: public-hooks (loads FtpPoller, DataProvider, RestHandler, FsUtil, Util)
        addPartCase(2, "public-hooks: AST interpreter prints the expected output", \testAst(), (("public-hooks",),));
        addPartCase(2, "public-hooks: IR, JIT, tiered and IR-tier execution print the output of the AST",
            \testModes(), (("public-hooks",),));
        addPartCase(2, "public-hooks: qcc executables print the output of the AST", \testCompiled(),
            (("public-hooks",),));

        # Part 3: stream-request (loads HttpServerUtil, HttpServer, reflection) — interpreted/JIT modes
        addPartCase(3, "stream-request: AST interpreter prints the expected output", \testAst(),
            (("stream-request",),));
        addPartCase(3, "stream-request: IR, JIT, tiered and IR-tier execution print the output of the AST",
            \testModes(), (("stream-request",),));

        # Part 4: stream-request — qcc compiled executables (-O0, -O3)
        addPartCase(4, "stream-request: qcc executables print the output of the AST", \testCompiled(),
            (("stream-request",),));

        # Part 5: final-hooks (loads FtpPoller, DataProvider, HttpServerUtil, RestHandler)
        addPartCase(5, "final-hooks: AST interpreter prints the expected output", \testAst(), (("final-hooks",),));
        addPartCase(5, "final-hooks: IR, JIT, tiered and IR-tier execution print the output of the AST",
            \testModes(), (("final-hooks",),));
        addPartCase(5, "final-hooks: qcc executables print the output of the AST", \testCompiled(),
            (("final-hooks",),));

        # Part 6: library-hooks (loads DataProvider, Schema, Sqlite3SqlUtil, RestHandler)
        addPartCase(6, "library-hooks: AST interpreter prints the expected output", \testAst(), (("library-hooks",),));
        addPartCase(6, "library-hooks: IR, JIT, tiered and IR-tier execution print the output of the AST",
            \testModes(), (("library-hooks",),));
        addPartCase(6, "library-hooks: qcc executables print the output of the AST", \testCompiled(),
            (("library-hooks",),));

        # Part 7: stale AOT module fallback check with library-hooks
        addPartCase(7, "a module loaded from its source in place of its out-of-date AOT module refuses the same "
            "accesses", \testStaleModule());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! the programs from @p list that can run here
    private list<string> runnablePrograms(list<string> prog_list) {
        return sqlite3_missing ? (select prog_list, !inlist($1, Sqlite3Programs)) : prog_list;
    }

    #! ends a test case with a skip when programs were left out
    private skipIfLeftOut(list<string> prog_list) {
        if (sqlite3_missing && (select prog_list, inlist($1, Sqlite3Programs))) {
            testSkip(sqlite3_missing);
        }
    }

    private string expected(string name) {
        return ReadOnlyFile::readTextFile(dir + "/" + name + ".expected");
    }

    #! runs the program in a mode; ir_tier: tiered execution on the IR tier (ExecModeHarness::IRTierEnv)
    private string run(string name, string mode, *bool ir_tier) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s -b --enable-debug "
            "--exec-mode=%s %s/%s.q", qore_bin, mode, dir, name), NOTHING,
            ir_tier ? ExecModeHarness::IRTierEnv : NOTHING);
        assertEq(0, r.rc, sprintf("%s %s: exit status (output: %y)", name, ir_tier ? ExecModeHarness::IRTierName
            : mode, r.out));
        return r.stdout;
    }

    testAst(list<string> prog_list) {
        foreach string name in (runnablePrograms(prog_list)) {
            assertEq(expected(name), run(name, "ast"), name + " ast");
        }
        skipIfLeftOut(prog_list);
    }

    testModes(list<string> prog_list) {
        foreach string name in (runnablePrograms(prog_list)) {
            foreach string mode in (NonAstModes) {
                assertEq(expected(name), run(name, mode), name + " " + mode);
            }
            # the IR tier of tiered execution runs the calls in the IR interpreter
            assertEq(expected(name), run(name, "tiered", True), name + " " + ExecModeHarness::IRTierName);
        }
        skipIfLeftOut(prog_list);
    }

    #! returns the qcc of the test
    private string qccBin() {
        string qcc_bin = ENV.QCC_BIN ?? dirname(qore_bin) + "/qcc";
        return is_file(qcc_bin) ? qcc_bin : "qcc";
    }

    #! compiles a program with qcc; skips the test case if it cannot
    private compile(string src, string exe, string opt) {
        int rc;
        string out = backquote(sprintf("%s -O%s -o %s %s 2>&1", qccBin(), opt, exe, src), \rc);
        if (rc || !is_file(exe)) {
            testSkip("qcc is not available or cannot compile " + src + ": " + out);
        }
    }

    #! runs an executable that qcc compiled from a program and checks its output
    /** @param quiet_loader_warnings if @ref True, the module loader's warnings are only returned (see
        ExecModeHarness::run_command())

        @return the result of the run, with the module loader's warnings, which are not output of the program
    */
    private hash<ExecModeHarness::ModeRunResult> runCompiled(string name, string exe, string label,
            *bool quiet_loader_warnings) {
        # -b must be the first argument of a compiled program
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s -b", exe),
            quiet_loader_warnings);
        assertEq(0, r.rc, sprintf("%s: exit status (output: %y)", label, r.out));
        assertEq(expected(name), r.stdout, label);
        # the program writes nothing else to stderr (the native compilation trace is not output either)
        assertEq("", r.stderr, label + ": stderr");
        return r;
    }

    testCompiled(list<string> prog_list) {
        TmpDir tmp("qore-sandbox-trusted-private-access-");
        foreach string name in (runnablePrograms(prog_list)) {
            foreach string opt in (("0", "3")) {
                string exe = sprintf("%s/%s-O%s", tmp.path, name, opt);
                compile(sprintf("%s/%s.q", dir, name), exe, opt);
                runCompiled(name, exe, sprintf("%s -O%s", name, opt));
            }
        }
        skipIfLeftOut(prog_list);
    }

    #! writes a file
    private static writeFile(string path, string data) {
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(data);
    }

    #! checks the module loader's warnings for StaleModule: one that its AOT module is out of date if \a stale, or none
    private checkLoaderWarnings(hash<ExecModeHarness::ModeRunResult> r, string qmod, bool stale, string label) {
        string text = sprintf("AOT module '%s' for feature '%s' is out of date", qmod, StaleModule);
        list<string> w = select r.loader_warnings, $1.find(text) != -1;
        assertEq(stale ? 1 : 0, w.size(), sprintf("%s: loader warnings: %y", label, r.loader_warnings));
    }

    testStaleModule() {
        if (sqlite3_missing) {
            testSkip(sqlite3_missing);
        }
        # the AOT module of the build of the interpreter
        string build_qmod = dirname(qore_bin) + "/qlib-qmod/" + StaleModule + ".qmod";
        if (!is_file(build_qmod)) {
            testSkip(sprintf("the build of %y has no AOT module %y", qore_bin, build_qmod));
        }
        string qlib = realpath(get_script_dir() + "/../../../../qlib");
        string src_orig = qlib + "/" + StaleModule + ".qm";
        string prog = ReadOnlyFile::readTextFile(dir + "/" + StaleProgram + ".q");
        int pos = prog.find(ModulePathLine);
        assertNeq(-1, pos, "the module path line of " + StaleProgram);
        assertEq(-1, prog.find(ModulePathLine, pos + 1), "one module path line in " + StaleProgram);

        TmpDir tmp("qore-sandbox-trusted-private-access-stale-");
        # False: a current AOT module, which is loaded; True: an out-of-date one, whose source is loaded in its place
        foreach bool stale in ((False, True)) {
            string kind = stale ? "source" : "qmod";
            string mdir = tmp.path + "/" + kind;
            assertEq(0, mkdir(mdir), "mkdir " + mdir);
            mdir = realpath(mdir);
            string qmod = mdir + "/" + StaleModule + ".qmod";
            copy_file(build_qmod, qmod);
            # a copy of a module without a depfile is not checked: it is loaded
            string loaded = qmod;
            if (stale) {
                # a source that differs from the one the AOT module was compiled from, and the module's depfile with
                # the fingerprint of the source that it was compiled from, of another size: the loader finds the
                # module out of date without hashing the source or comparing modification times
                string src = mdir + "/" + StaleModule + ".qm";
                writeFile(src, ReadOnlyFile::readTextFile(src_orig) + "# a change after the AOT module was compiled\n");
                writeFile(qmod + ".d", sprintf("%s: %s\n", qmod, src));
                writeFile(qmod + ".d.fingerprints", sprintf("# qore AOT module source fingerprints 1\n%d 0 "
                    "0000000000000000 %s\n", hstat(src_orig).size, src));
                loaded = src;
            }
            # the module directory is searched first, then the source qlib directory
            string path = sprintf("%%prepend-module-path \"%s\"\n%%prepend-module-path \"%s\"\n", qlib, mdir);

            # the module that is loaded
            string probe = mdir + "/probe.q";
            writeFile(probe, sprintf("%%modern\n%s%%requires %s\nprintf(\"%%s\\n\", get_module_hash().%s.filename);\n",
                path, StaleModule, StaleModule));
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s -b --exec-mode=ast %s",
                qore_bin, probe), True);
            assertEq(0, r.rc, sprintf("%s probe: exit status (output: %y)", kind, r.out));
            assertEq(loaded + "\n", r.stdout, kind + " probe: the module loaded");
            assertEq("", r.stderr, kind + " probe: stderr");
            checkLoaderWarnings(r, qmod, stale, kind + " probe");

            string src = mdir + "/" + StaleProgram + ".q";
            writeFile(src, prog.substr(0, pos) + path + prog.substr(pos + ModulePathLine.size()));
            foreach string mode in (("ast", "ir")) {
                string label = sprintf("%s %s %s", StaleProgram, kind, mode);
                r = ExecModeHarness::run_command(sprintf("%s -b --enable-debug --exec-mode=%s %s", qore_bin, mode,
                    src), True);
                assertEq(0, r.rc, sprintf("%s: exit status (output: %y)", label, r.out));
                assertEq(expected(StaleProgram), r.stdout, label);
                assertEq("", r.stderr, label + ": stderr");
                checkLoaderWarnings(r, qmod, stale, label);
            }
            foreach string opt in (("0", "3")) {
                string label = sprintf("%s %s -O%s", StaleProgram, kind, opt);
                string exe = sprintf("%s/%s-O%s", mdir, StaleProgram, opt);
                compile(src, exe, opt);
                checkLoaderWarnings(runCompiled(StaleProgram, exe, label, True), qmod, stale, label);
            }
        }
    }
}
