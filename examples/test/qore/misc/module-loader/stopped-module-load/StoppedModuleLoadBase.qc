# -*- mode: qore; indent-tabs-mode: nil -*-
# StoppedModuleLoadBase.qc: base class of the stopped module load tests

# Copyright 2026 Qore Technologies, s.r.o.

#! Compiles the fixtures and runs each case in a new process, in every execution mode
class StoppedModuleLoadBase inherits QUnit::Test {
    public {
        const Modes = ("ast", "ir", "jit", "tiered");
        #! the fixtures in the order in which they are compiled
        const Fixtures = ("StopLoadModule", "StopLoadNested", "StopLoadDependency", "StopLoadOuter");
    }

    private {
        string qore_bin;
        string dir = get_script_dir() + DirSep + "stopped-module-load";
        TmpDir tmp("qore-stopped-load-");
        #! the directory of the fixtures of each form
        hash<string, string> forms;
    }

    constructor(string name) : QUnit::Test(name, "1.0", \ARGV) {
        qore_bin = TestInterpreter::qore_interpreter();
        forms.source = dir;
        # a module outside of the directories of the module path, which sandboxed code chooses by its path
        copyFixture("StopLoadTenant.qm", tmp.path, "tenant" + DirSep);

        addTestCase("compiling the fixtures", \compileTest());
    }

    compileTest() {
        string qcc = TestInterpreter::require_qcc_compiler();
        foreach string opt in (("O0", "O3")) {
            string path = tmp.path + DirSep + opt;
            mkdir(path);
            copyFixture("StopLoadSync.qm", path);
            foreach string mod in (Fixtures) {
                hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf(
                    "%s %s -%s --module --strip-source -o %s %s", getModuleEnv(path), qcc, opt,
                    path + DirSep + mod + ".qmod", dir + DirSep + mod + ".qm"));
                assertEq(0, r.rc, mod + " " + opt + ": " + r.out);
            }
            forms{opt} = path;
        }
    }

    #! runs a case in every mode at the same time, with every form of the fixtures
    private check(string script, string args, string expected, *bool source_only) {
        foreach string form in (source_only ? ("source",) : keys forms) {
            Queue results();
            foreach string mode in (Modes) {
                string cmd = sprintf("%s %s -b --enable-debug --exec-mode=%s %s %s", getModuleEnv(forms{form}),
                    qore_bin, mode, dir + DirSep + script, args);
                background runCase(results, mode, cmd);
            }
            hash<string, hash<auto>> done;
            for (int i = 0; i < Modes.size(); ++i) {
                hash<auto> h = results.get();
                done{h.mode} = h;
            }
            foreach string mode in (Modes) {
                string label = sprintf("%s: %s, %s", args, form, mode);
                assertNothing(done{mode}.error, label + ": run");
                hash<ExecModeHarness::ModeRunResult> r = done{mode}.result;
                assertEq(expected, r.stdout, label);
                assertEq("", r.stderr, label + ": stderr");
                assertEq(0, r.rc, label + ": exit status");
            }
        }
    }

    #! runs a command and sends its result
    private runCase(Queue results, string mode, string cmd) {
        try {
            results.push({"mode": mode, "result": ExecModeHarness::run_command(cmd)});
        } catch (hash<ExceptionInfo> ex) {
            results.push({"mode": mode, "error": get_exception_string(ex)});
        }
    }

    #! copies a fixture to another directory
    private copyFixture(string name, string path, string subdir = "") {
        File f();
        f.open2(path + DirSep + name, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(ReadOnlyFile::readTextFile(dir + DirSep + subdir + name));
    }

    #! returns the environment of a command that finds the fixtures of the given directory
    private string getModuleEnv(string path) {
        return sprintf("QORE_MODULE_DIR=%s:%s:%s", path, realpath(get_script_dir() + "/../../../../../qlib"),
            ENV.QORE_MODULE_DIR ?? "");
    }
}
