# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the QlibAllModulesLoad-<n>.qtest tests: each runs one part of them, so that each takes a short time,
# and together they run every case (see addPartCase())

#! Every qlib module declares the functional domains that its own code uses, except the modules that are not meant
#! for restricted Programs
/** A library module is parsed with its own options, whatever Program loads it (qore#6874), so each module is loaded
    with the restrictions added to its own options by a module parse option mask (load_module_masked()), which the
    domains that its header declares remove as before; a module that uses a domain that it does not declare is refused
    then.

    Parts 1, 3 and 4 (#5803, #6954), each with one time-balanced third of the modules: with \c PO_NO_PROCESS_CONTROL,
    \c PO_NO_THREAD_CONTROL, \c PO_NO_GUI, \c PO_NO_EMBEDDED_LOGIC, \c PO_NO_LOCALE_CONTROL and
    \c PO_NO_UNCONTROLLED_APIS,
    a qlib module loads only if it declares the functional domains its own code uses in its module header.  The modules
    that are not meant for restricted Programs (servers, the debugger, line coverage, the language server, the REPL and
    the modules built on them) stay undeclared; see design/user-functional-domains.md.  Both sides are checked, so a
    new qlib module that needs a domain but does not declare it fails here, and so does a refused module that was
    changed to load without an entry in the list.  Any load error other than a missing optional binary module
    dependency also fails.

    Part 2 (#6438): with \c PO_NO_TERMINAL_IO every qlib module loads, except the modules that are terminal modules
    by design (QUnit, TerminalFormat, and the debugger and language server modules whose own code uses the members
    that declare terminal I/O, the capture of the process's output and the language server's transport, or that
    require such a module, qore#8205):
    a library module must not call a terminal I/O
    function, which such a Program refuses at parse time, anywhere in its code, but write to the \c stdout or
    \c stderr constants, which need terminal I/O only when they are written.  So a new qlib module that calls
    \c printf() fails here, and so does a terminal module that was changed to load without terminal I/O.

    A module that does not load for another reason (a missing binary module) is skipped.  A module that is loaded
    already is not parsed again, so each module is loaded in a child process of its own.
*/
class QlibAllModulesLoadBase inherits QUnit::Test {
    private {
        string qore_bin;
        string libqore_dir;
        string qlib_dir;

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! holds the child scripts and the list of modules
        TmpDir tmp("qore-qlib-all-modules-load-");

        #! the modules that are not meant for restricted Programs and must stay refused
        const NotForRestricted = (
            "QLS", "QoreRepl", "DebugUtil", "DebugCmdLine", "DebugLinenoiseCmdLine", "DebugProgramControl",
            "DebugHandler", "DebugMcpServer", "VscDebugAdapter", "LineCoverage", "HttpServer", "HttpServerAsyncIo",
            "MllpUtil", "A2aServerHandler", "GraphQLHandler", "McpServerHandler", "ServerSentEventHandler",
            "ServiceLifecycle", "UrlDownloader", "CommandLineValues", "DebugWebSocket", "Qget",
        );

        #! the terminal modules, which a Program without terminal I/O cannot load
        /** The debugger's program control (and DebugHandler and DebugMcpServer, which require it) and the debug
            adapter capture the process's output, and the language server's transport is the process's standard input
            and output (members that declare TERMINAL_IO, qore#8205); the module
            of the qget tool requires TerminalFormat
        */
        const TerminalModules = ("QUnit", "TerminalFormat", "DebugProgramControl", "DebugHandler", "DebugMcpServer",
            "VscDebugAdapter", "QLS", "Qget");

        #! known optional binary/external modules that may be absent in a minimal build;
        #! a missing module outside this set (such as a misspelled qlib %requires) fails the test
        const OptionalBinaryModules = {
            "astparser": True,
            "avro": True,
            "dataframe": True,
            "freetds": True,
            "i18n": True,
            "jni": True,
            "json": True,
            "krb5": True,
            "linenoise": True,
            "logger_bin": True,
            "ml": True,
            "mongodb": True,
            "mysql": True,
            "ocr": True,
            "odbc": True,
            "openldap": True,
            "oracle": True,
            "pgsql": True,
            "protobuf": True,
            "python": True,
            "reflection": True,
            "sqlite3": True,
            "ssh2": True,
            "tokenizer": True,
            "v8": True,
            "xml": True,
            "yaml": True,
            "zmq": True,
        };

        const AllModulesOptions = "PO_NO_PROCESS_CONTROL | PO_NO_THREAD_CONTROL | PO_NO_GUI"
            " | PO_NO_EMBEDDED_LOGIC | PO_NO_LOCALE_CONTROL | PO_NO_UNCONTROLLED_APIS";

        #! heavy modules (measured longest to load) pinned to the 3 slices of testAllModules() so that no slice gets
        #! two top outliers; each name appears once and is queued first for xargs so long loads start immediately
        const HeavyModuleSlices = (
            ("MistralDataProvider", "GoogleDocumentAiDataProvider", "ExaDataProvider"),
            ("StripeDataProvider", "TogetherDataProvider", "GitLabDataProvider", "GitHubDataProvider",
                "KlaviyoDataProvider", "IntercomDataProvider"),
            ("AzureOpenAiDataProvider", "BedrockDataProvider", "FireworksDataProvider", "LlamaParseDataProvider",
                "UnstructuredDataProvider", "PineconeDataProvider"),
        );

        #! the child script: loads the module with the given restrictions added to its own options and prints
        #! \c "loaded" or the error
        const ChildScript = "%%new-style
%%strict-args
try {
    load_module_masked(ARGV[0], 0, %s);
    printf(\"loaded\\n\");
} catch (hash<ExceptionInfo> ex) {
    printf(\"%%s: %%s\\n\", ex.err, ex.desc);
}
";
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        qlib_dir = realpath(get_script_dir() + "/../../../../../qlib");

        addPartCase(1, "every qlib module loads in a restricted Program or is not meant for it, slice 1 of 3",
            \testAllModules(), 0);
        addPartCase(3, "every qlib module loads in a restricted Program or is not meant for it, slice 2 of 3",
            \testAllModules(), 1);
        addPartCase(4, "every qlib module loads in a restricted Program or is not meant for it, slice 3 of 3",
            \testAllModules(), 2);
        addPartCase(1, "the module that writes to file locations loads without external information",
            \testExternalInfo());
        addPartCase(1, "unmatched load errors fail classification", \testUnmatchedLoadErrorFails());
        addPartCase(1, "the list of modules that are not meant for restricted Programs names existing modules",
            \testListNamesModules());
        addPartCase(2, "every qlib module but the terminal modules loads first in a Program without terminal I/O",
            \testTerminalIo());
        addPartCase(2, "the list of terminal modules names existing modules", \testListNamesTerminalModules());

        set_return_value(main());
    }

    #! adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! returns the names of the qlib modules: Name.qm and Name/Name.qm
    private list<string> getModules() {
        list<string> rv = ();
        Dir d();
        d.chdir(qlib_dir);
        foreach string f in (d.listFiles()) {
            if (f =~ /\.qm$/) {
                rv += f.substr(0, -3);
            }
        }
        foreach string dn in (d.listDirs()) {
            if (is_file(qlib_dir + "/" + dn + "/" + dn + ".qm")) {
                rv += dn;
            }
        }
        return rv;
    }

    #! loads all modules in parallel, each in a process of its own with the given restrictions added to its options,
    #! and returns the first output line by module
    private hash<string, string> loadAll(list<string> mods, string options, *string extra_mod_dir) {
        string script = tmp.path + "/restricted.q";
        File f();
        f.open2(script, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(sprintf(ChildScript, options));
        f.close();
        string list_file = tmp.path + "/modules";
        f.open2(list_file, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(mods.join("\n") + "\n");
        f.close();
        *string env_dir = ENV.QORE_MODULE_DIR;
        string mod_dir = env_dir ? qlib_dir + ":" + env_dir : qlib_dir;
        if (extra_mod_dir) {
            mod_dir = extra_mod_dir + ":" + mod_dir;
        }
        # one line per module: <module>|<first line of the child's output>
        string worker = sprintf("out=$(LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s QORE_MODULE_DIR=%s %s -b "
            "%s \"$1\" 2>/dev/null | head -1); echo \"$1|$out\"", libqore_dir, libqore_dir, libqore_dir, mod_dir,
            qore_bin, script);
        string cmd = sprintf("xargs -P 8 -n 1 sh -c %s sh < %s", shellQuote(worker), list_file);
        hash<string, string> rv();
        foreach string line in (backquote(cmd).split("\n")) {
            if (!line) {
                continue;
            }
            int i = line.find("|");
            rv{line.substr(0, i)} = line.substr(i + 1);
        }
        return rv;
    }

    private static string shellQuote(string str) {
        return "'" + replace(str, "'", "'\\''") + "'";
    }

    #! returns True only if the child's load error is a known optional binary module dependency that is absent
    private static bool isMissingBinaryModuleError(string out) {
        *list<*string> m = (out =~ x/^LOAD-MODULE-ERROR: feature '([^']+)' is not builtin and no module with this name could be found/);
        if (!m) {
            m = (out =~ x/^MODULE-LOAD-ERROR: .*requires module '([^']+)', which could not be loaded/);
        }
        return m && m[0] && OptionalBinaryModules{m[0]} ? True : False;
    }

    #! classifies a child module load output as "loaded", "restricted", "missing-module", or "error"
    private static string classifyLoadResult(string out, bool restricted) {
        if (out == "loaded") {
            return "loaded";
        }
        if (restricted) {
            return "restricted";
        }
        if (isMissingBinaryModuleError(out)) {
            return "missing-module";
        }
        return "error";
    }

    #! evaluates Part 1 load results and returns a failure message for every module that does not satisfy the contract
    private static list<string> collectAllModulesFailures(list<string> mods, hash<string, string> res) {
        list<string> failures = ();
        foreach string mod in (mods) {
            string out = res{mod} ?? "";
            bool restricted = out =~ /parse options do not allow|conflicts with parse option|PO_NO_|restricted by current parse options|capabilities that are not allowed/;
            string status = classifyLoadResult(out, restricted);
            if (inlist(mod, NotForRestricted)) {
                # a refused module stays refused, unless a missing optional binary module stops it first
                if (status == "loaded") {
                    failures += sprintf("%s is not meant for restricted Programs but loads: remove it from the list",
                        mod);
                } else if (status != "restricted" && status != "missing-module") {
                    failures += sprintf("%s failed with an unexpected error instead of a parse-option restriction: %y",
                        mod, out);
                }
            } else if (status == "missing-module") {
                # skip modules whose optional binary dependency is not installed
            } else if (status == "restricted") {
                failures += sprintf("%s must declare the functional domains its own code uses in its module header: %y",
                    mod, out);
            } else if (status != "loaded") {
                failures += sprintf("%s failed to load with an unexpected error: %y", mod, out);
            }
        }
        return failures;
    }

    #! evaluates Part 2 load results and returns a failure message for every module that does not satisfy the contract
    private static list<string> collectTerminalIoFailures(list<string> mods, hash<string, string> res) {
        list<string> failures = ();
        foreach string mod in (mods) {
            string out = res{mod} ?? "";
            # refused for terminal I/O (the only restriction of the child): a terminal I/O function or class at
            # parse time, or a reflection access that the restriction makes the caller subject to
            bool restricted = out =~ /TERMINAL_IO|parse options do not allow|capabilities that are not allowed/
                || out =~ /REFLECTION-ACCESS-ERROR/;
            string status = classifyLoadResult(out, restricted);
            if (inlist(mod, TerminalModules)) {
                # a terminal module stays refused, unless a missing optional binary module stops it first
                if (status == "loaded") {
                    failures += sprintf("%s is a terminal module but loads without terminal I/O: remove it from the list",
                        mod);
                } else if (status != "restricted" && status != "missing-module") {
                    failures += sprintf("%s failed with an unexpected error instead of a terminal I/O restriction: %y",
                        mod, out);
                }
            } else if (status == "missing-module") {
                # skip modules whose optional binary dependency is not installed
            } else if (status == "restricted") {
                failures += sprintf("%s must not call terminal I/O functions; write to the stdout or stderr constants, "
                    "which need terminal I/O only when they are written: %y", mod, out);
            } else if (status != "loaded") {
                failures += sprintf("%s failed to load with an unexpected error: %y", mod, out);
            }
        }
        return failures;
    }

    #! returns the modules for slice \a slice (0..2) of testAllModules(), placing pinned heavy modules first and
    #! distributing all remaining modules by sorted index modulo 3 so all 3 slices partition getModules() exactly
    private static list<string> sliceModules(list<string> mods, int slice) {
        hash<string, bool> present = map {$1: True}, mods;
        hash<string, bool> pinned = {};
        foreach list<string> group in (HeavyModuleSlices) {
            foreach string m in (group) {
                pinned{m} = True;
            }
        }
        list<string> rv = select HeavyModuleSlices[slice], present{$1};
        list<string> rest = sort(select mods, !pinned{$1});
        rv += map $1, rest, $# % HeavyModuleSlices.size() == slice;
        return rv;
    }

    #! orders all modules with pinned heavy modules first so xargs starts the slowest loads immediately
    private static list<string> orderHeavyFirst(list<string> mods) {
        hash<string, bool> present = map {$1: True}, mods;
        list<string> heavy = ();
        hash<string, bool> heavy_set = {};
        foreach list<string> group in (HeavyModuleSlices) {
            foreach string m in (group) {
                if (present{m}) {
                    heavy += m;
                    heavy_set{m} = True;
                }
            }
        }
        return heavy + sort(select mods, !heavy_set{$1});
    }

    testAllModules(int slice) {
        list<string> all_mods = getModules();
        assertGt(100, all_mods.size());
        list<string> mods = sliceModules(all_mods, slice);
        hash<string, string> res = loadAll(mods, AllModulesOptions);
        assertEq(mods.size(), res.size());
        list<string> failures = collectAllModulesFailures(mods, res);
        assertEq((), failures, failures.join("\n"));
    }

    #! FileLocationHandler reads the current directory, which needs the functional domain EXTERNAL_INFO (qore#9760)
    testExternalInfo() {
        list<string> mods = ("FileLocationHandler",);
        assertEq({"FileLocationHandler": "loaded"}, loadAll(mods, "PO_NO_EXTERNAL_INFO"));
    }

    testUnmatchedLoadErrorFails() {
        string bad_dir = tmp.path + "/badmod";
        mkdir(bad_dir);
        File f();
        f.open2(bad_dir + "/BadSyntaxLoadTest.qm", O_CREAT | O_TRUNC | O_WRONLY);
        f.write("%modern\nmodule BadSyntaxLoadTest { version = \"1.0\"; }\nsub broken( {\n");
        f.close();
        f.open2(bad_dir + "/BadRequiresLoadTest.qm", O_CREAT | O_TRUNC | O_WRONLY);
        f.write("%modern\n%requires MisspelledQlibMod\nmodule BadRequiresLoadTest { version = \"1.0\"; }\n");
        f.close();

        # Drive the exact testAllModules() verification path with real child loads
        hash<string, string> res = loadAll(("BadSyntaxLoadTest", "BadRequiresLoadTest"), AllModulesOptions, bad_dir);
        assertEq(2, res.size());

        list<string> syntax_failures = collectAllModulesFailures(("BadSyntaxLoadTest",), res);
        assertEq(1, syntax_failures.size(), sprintf("syntax error must fail testAllModules: %y", res.BadSyntaxLoadTest));
        assertRegex("unexpected error", syntax_failures[0]);

        list<string> req_failures = collectAllModulesFailures(("BadRequiresLoadTest",), res);
        assertEq(1, req_failures.size(),
            sprintf("misspelled qlib %%requires must fail testAllModules: %y", res.BadRequiresLoadTest));
        assertRegex("unexpected error", req_failures[0]);

        # Also verify Part 2's verification path fails on syntax errors and misspelled qlib %requires
        assertEq(1, collectTerminalIoFailures(("BadSyntaxLoadTest",), res).size());
        assertEq(1, collectTerminalIoFailures(("BadRequiresLoadTest",), res).size());

        # Empty output (e.g. child crash) fails both paths; a known optional binary module is skipped
        assertEq(1, collectAllModulesFailures(("CrashedMod",), {"CrashedMod": ""}).size());
        assertEq(1, collectTerminalIoFailures(("CrashedMod",), {"CrashedMod": ""}).size());
        assertEq((), collectAllModulesFailures(("OptBinMod",), {
            "OptBinMod": "LOAD-MODULE-ERROR: feature 'protobuf' is not builtin and no module with this name could be found",
        }));
        assertEq((), collectAllModulesFailures(("OkMod",), {"OkMod": "loaded"}));
    }

    testListNamesModules() {
        list<string> all_mods = getModules();
        foreach string mod in (NotForRestricted) {
            assertTrue(inlist(mod, all_mods), mod);
        }
        # verify every pinned heavy module exists once and the 3 slices partition all_mods exactly
        hash<string, bool> seen = {};
        foreach list<string> group in (HeavyModuleSlices) {
            foreach string mod in (group) {
                assertTrue(inlist(mod, all_mods), mod);
                assertFalse(seen.hasKey(mod), mod);
                seen{mod} = True;
            }
        }
        list<string> combined = ();
        for (int s = 0; s < HeavyModuleSlices.size(); ++s) {
            combined += sliceModules(all_mods, s);
        }
        assertEq(sort(all_mods), sort(combined));
    }

    testTerminalIo() {
        list<string> mods = orderHeavyFirst(getModules());
        assertGt(100, mods.size());
        hash<string, string> res = loadAll(mods, "PO_NO_TERMINAL_IO");
        assertEq(mods.size(), res.size());
        list<string> failures = collectTerminalIoFailures(mods, res);
        assertEq((), failures, failures.join("\n"));
    }

    testListNamesTerminalModules() {
        list<string> mods = getModules();
        foreach string mod in (TerminalModules) {
            assertTrue(inlist(mod, mods), mod);
        }
    }
}
