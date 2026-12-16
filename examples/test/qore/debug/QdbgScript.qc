# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Runs qdbg with a script of commands on its input: with input that is not a terminal, a command that resumes a
# thread returns when the thread stops again or stops being debugged, and the first command is processed when the
# program has attached to the debugger, so each command of the script is processed at the stop that it is written
# for, without waiting for any time
#
# The cases are split into parts, each run by a QdbgScript-<part>.qtest, so that no test takes long: every debugger
# tool that a case starts parses its modules, which takes a long time under ThreadSanitizer (see addPartCase())

%ifndef NoProcess
public class QdbgScriptBase inherits QUnit::Test {
    private {
        #! the program that is debugged; the comments are the line numbers
        const Program = "%modern\n"                                         # 1
            "int sub add(int a, int b) {\n"                                  # 2
            "    int sum = a + b;\n"                                         # 3
            "    return sum;\n"                                              # 4
            "}\n"                                                            # 5
            "hash<auto> h = {\"name\": \"invoice\", \"lines\": (1, 2, 3)};\n"  # 6
            "int total = add(2, 3);\n"                                       # 7
            "printf(\"total: %d %y\\n\", total, h);\n";                      # 8

        #! a program for the jump command (qore#5566); the comments are the line numbers
        const JumpProgram = "%modern\n"                                     # 1
            "printf(\"a\\n\");\n"                                          # 2
            "printf(\"b\\n\");\n"                                          # 3
            "int m = 5;\n"                                                  # 4
            "printf(\"c %d\\n\", m);\n";                                   # 5

        #! a program whose line 4 runs five times, with i from 0 to 4; the comments are the line numbers
        const LoopProgram = "%modern\n"                                     # 1
            "int total = 0;\n"                                              # 2
            "for (int i = 0; i < 5; ++i) {\n"                               # 3
            "    total += i;\n"                                             # 4
            "}\n"                                                           # 5
            "printf(\"total: %d\\n\", total);\n";                          # 6

        #! a program with a line of three statements, calls to step into, a caught and an uncaught exception
        const FeatureProgram = "%modern\n"                                   # 1
            "int sub g(int x) { return x * 10; }\n"                           # 2
            "hash<auto> h = {\"name\": \"é\", \"lines\": (1, 2, 3)};\n"      # 3
            "string s = \"é😀\"; int x = g(1); int y = g(g(2));\n"           # 4
            "try { throw \"CAUGHT\"; } catch (hash<ExceptionInfo> ex) {}\n"   # 5
            "printf(\"%d %d %y\\n\", x, y, h.lines);\n"                      # 6
            "throw \"UNCAUGHT\";\n";                                         # 7

        #! a program with a thread that runs while the initial thread is stopped
        const ThreadProgram = "%modern\n"                                    # 1
            "our bool done;\n"                                                # 2
            "Counter c(1);\n"                                                 # 3
            "Counter running(1);\n"                                           # 4
            "background sub () { on_exit c.dec(); running.dec(); int n; while (!done) { ++n; } "
                "printf(\"thread done\\n\"); }();\n"                           # 5
            "running.waitForZero();\n"                                        # 6
            "done = True;\n"                                                  # 7
            "c.waitForZero();\n";                                             # 8

        #! a program whose initial thread waits for a thread that calls add(), and then calls add() itself; the comments
        #! are the line numbers
        /** The thread ends only after the initial thread has passed its call, so the command that resumes the thread
            returns at the pause of the initial thread: nothing else can happen first
        */
        const TwoThreadProgram = "%modern\n"                                # 1
            "int sub add(int a, int b) {\n"                                  # 2
            "    int sum = a + b;\n"                                         # 3
            "    return sum;\n"                                              # 4
            "}\n"                                                            # 5
            "Counter called(1); Counter passed(1);\n"                        # 6
            "background sub () { int x = add(1, 1); called.dec(); passed.waitForZero(); }();\n"  # 7
            "called.waitForZero();\n"                                        # 8
            "printf(\"total: %d\\n\", add(2, 3));\n"                       # 9
            "passed.dec();\n";                                               # 10

        #! a program whose initial thread waits until the debugger ends it, and whose other thread calls add() and ends;
        #! the comments are the line numbers
        const ThreadEndProgram = "%modern\n"                                # 1
            "int sub add(int a, int b) {\n"                                  # 2
            "    int sum = a + b;\n"                                         # 3
            "    return sum;\n"                                              # 4
            "}\n"                                                            # 5
            "Counter forever(1);\n"                                           # 6
            "background sub () { int x = add(1, 1); }();\n"                   # 7
            "forever.waitForZero();\n";                                       # 8

        #! a program with a long list and a function that is called in a loop
        const DisplayProgram = "%modern\n"                                   # 1
            "list<int> big = range(0, 249);\n"                                # 2
            "int sub f(int a) { int b = a * 2; return b; }\n"                 # 3
            "int total = 0;\n"                                                # 4
            "for (int i = 0; i < 3; ++i) { total += f(i); }\n"                # 5
            "printf(\"%d\\n\", total);\n";                                   # 6

        #! the time that a command waits for a pause of a running thread: only a limit for a failure, as the thread
        #! pauses at its next statement, however long that takes on a machine under load
        const PauseBound = "--pause-timeout=60000";

        #! the time after which readStdoutUntil() would stop reading the output of a child: longer than the time limit
        #! of the test's run (600 s), so the output or its end is what it waits for
        const ReadOutputLimit = 1h;

        #! bounded wait time for child processes expected to exit on their own
        const DefaultWaitTimeout = DebugToolRunner::DefaultRunTimeout;

        string qore_exe = QdbgScriptBase::getQoreExecutable();
        string qdbg = normalize_dir(get_script_dir() + "/../../../../bin/qdbg");
        string qdbg_remote = normalize_dir(get_script_dir() + "/../../../../bin/qdbg-remote");
        string qdbg_server = normalize_dir(get_script_dir() + "/../../../../bin/qdbg-server");
        string qdbg_vsc_adapter = normalize_dir(get_script_dir() + "/../../../../bin/qdbg-vsc-adapter");
        string qlib_dir = normalize_dir(get_script_dir() + "/../../../../qlib");

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! runs the debugger tools, and ends those that still run after a case or at the end of the test
        DebugToolRunner runner();
    }

    #! returns the qore executable to run qdbg with; a relative path is made absolute, as qdbg runs in a temporary
    #! directory
    static string getQoreExecutable() {
        string exe = TestInterpreter::qore_interpreter();
        if (exe =~ /\// && !absolute_path(exe)) {
            exe = normalize_dir(getcwd() + DirSep + exe);
        }
        return exe;
    }

    #! adds the cases of the part given; part 1 has the remote debugger with a token, part 2 the other cases of
    #! qdbg-remote, part 3 the commands of a stopped program, part 4 threads, pauses and quitting and part 5 the usage
    #! and the errors at the start of the tools: each part takes less than 150 s under ThreadSanitizer
    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(3, "a script of commands", \scriptTest());
        addPartCase(3, "a program without statements", \emptyProgramTest());
        addPartCase(3, "conditions, hit conditions and log messages of breakpoints", \breakpointConditionTest());
        addPartCase(3, "exception filters, columns, step-in targets and variables", \featureTest());
        addPartCase(3, "all threads stop together", \stopAllTest());
        addPartCase(3, "exceptions by code", \exceptionCodeTest());
        addPartCase(3, "display expressions, pages of values and columns of the call stack", \displayTest());
        addPartCase(1, "qdbg-remote with a debug server that requires a token", \remoteTest());
        addPartCase(2, "JSON output of qdbg-remote", \remoteJsonTest());
        addPartCase(2, "SIGTERM ends qdbg and qdbg-remote", \signalTest());
        addPartCase(4, "commands of threads, frames and steps", \threadCommandTest());
        addPartCase(4, "quitting while a thread is stopped", \quitTest());
        addPartCase(4, "help and errors", \helpTest());
        addPartCase(4, "shortcuts as in other debuggers", \shortcutTest());
        addPartCase(4, "moving a stopped thread to another statement", \jumpTest());
        addPartCase(4, "threads that start, pause and end", \threadStartTest());
        addPartCase(4, "frames, breakpoints and ending the program as in other debuggers", \frameKillTest());
        addPartCase(3, "files of commands: the init file, -x and script", \commandFileTest());
        addPartCase(3, "session files with breakpoints and settings", \sessionFileTest());
        addPartCase(3, "expressions and texts with quotes and spaces; NOTHING and NULL", \expressionTextTest());
        addPartCase(3, "time zones", \timeZoneTest());
        addPartCase(3, "hints for exceptions that match a common pitfall", \trapHintTest());
        addPartCase(3, "JSON output", \jsonOutputTest());
        addPartCase(3, "JSON output: hints and the end of the program", \jsonExceptionTest());
        addPartCase(4, "the time that a command waits for a thread to pause", \waitTimeoutTest());
        addPartCase(4, "quitting while the program runs", \quitRunningTest());
        addPartCase(4, "pausing threads that log, and the ends of the threads of a program", \threadEndTest());
        addPartCase(4, "a pause in blocks, and the threads of logpoints in JSON output", \pauseBlockTest());
        addPartCase(3, "conditions are checked when they are set", \conditionCheckTest());
        addPartCase(3, "top-level local variables in functions", \topLevelVarTest());
        addPartCase(5, "the usage of the debugger tools", \usageTest());
        addPartCase(5, "errors at the start of qdbg and qdbg-server", \startupErrorTest());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! ends the children of a case that still run, as after a failure
    tearDown() {
        runner.stopAll();
    }

    #! ends the children that still run at the end of the test
    globalTearDown() {
        runner.stopAll();
    }

    #! returns the environment of a debugger tool: the module path of the test and the qlib directory
    private hash<string, string> toolEnv() {
        *string module_dir = ENV.QORE_MODULE_DIR;
        return {"QORE_MODULE_DIR": qlib_dir + (module_dir ? ":" + module_dir : "")};
    }

    #! runs qdbg for the program with the commands on its input and returns its output and exit code
    /** @param home the home folder of qdbg, for its init file; without it, qdbg runs no init file (-n), so that the
        init file of the user does not change the test
    */
    private hash<auto> runQdbg(string program, list<string> commands, *list<string> args, *string home) {
        TmpDir tmp("qore-qdbg-test-");
        File f();
        f.open2(tmp.path + "/target.q", O_CREAT | O_WRONLY | O_TRUNC);
        f.write(program);
        f.close();
        f.open2(tmp.path + "/commands", O_CREAT | O_WRONLY | O_TRUNC);
        f.write(commands.join("\n") + "\n");
        f.close();
        hash<string, string> env = toolEnv();
        if (home) {
            env.HOME = home;
        }
        # -y . disables the command history file
        hash<auto> res = runner.run(tmp.path, env, (qore_exe, qdbg, "-y", ".", "--no-color") + (home ? () : ("-n",))
            + (args ?? ()) + ("target.q",), tmp.path + "/commands");
        string out = res.out;
        int rc = res.rc;
        # loader warnings of AOT modules that are out of date are about the environment, not output of qdbg
        out = (select out.split("\n"), $1 !~ /^warning: (AOT|binary) module/).join("\n");
        if (m_options.verbose > 1) {
            printf("%s\n", out);
        }
        return {"out": out, "rc": rc};
    }

    #! asserts that each wait for a pause that a command requested ended with a pause or the end of a thread
    /** For a program whose threads all run statements or end, which pause at once when a pause is requested: a wait
        that runs out its time means an event of the program that the debugger missed, not a slow machine
    */
    private assertNoMissedPause(string out) {
        assertFalse(out =~ /No thread paused within [0-9]+ ms after the request/, out);
    }

    #! asserts that the strings are in the output in the order given
    private assertInOrder(string out, list<string> strings) {
        int pos = 0;
        foreach string s in (strings) {
            int i = out.find(s, pos);
            assertGt(-1, i, sprintf("%y after offset %d", s, pos));
            if (i < 0) {
                return;
            }
            pos = i + s.size();
        }
    }

    scriptTest() {
        hash<auto> res = runQdbg(Program, (
            # at the start of the program, expressions are evaluated with its code and there are no local variables
            "eval add(20, 22)",
            "thread local",
            "break create add",
            "break create target.q 8",
            "go run",
            "bt",
            "thread local",
            "thread local a",
            "thread local nosuch",
            "go run",
            "thread local total",
            "eval h.lines[1] + total",
            "eval nosuch",
            # the thread ends with the program, and is resumed then
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at the start of the program (thread 2)",
            "integer add(20, 22) = 42",
            "no local vars in frame",
            "Breakpoint 1 created at ",
            "Breakpoint 2 created at ", "target.q:8",
            # the commands after "go run" are processed at the stop in add()
            "Paused at breakpoint 1 at ", "target.q:3 (thread 2)",
            # each frame is named after its function, and the frames of the debugger are not shown
            "Call stack of thread 2:", "* 0  add() at ", "target.q:3", "  1  <top level> at ", "target.q:7:1",
            "local vars in frame: sum, argv, b, a",
            "integer a = 2",
            "there is no local var \"nosuch\"",
            # and at the stop at line 8
            "Paused at breakpoint 2 at ", "target.q:8",
            "integer total = 5",
            # an expression with the local variables of the frame
            "integer h.lines[1] + total = 7",
            "DEBUG-EVALUATE-ERROR",
            "total: 5",
            "Thread 2 ended",
        ));
        assertFalse(res.out =~ /Program::run|qdbg/, "the frames of the debugger are not shown");
        # the end of the code of the run is not shown as the raw data of its event (qore#9438)
        assertFalse(res.out =~ /cmd: "exit"/, "the exit event of the run is not shown");
        # no command was processed when the thread was not stopped
        assertFalse(res.out =~ /is not stopped/, "no command is processed when the thread is not stopped");
        assertFalse(res.out =~ /there is no current program/, "no command is processed before the program attaches");
    }

    breakpointConditionTest() {
        hash<auto> res = runQdbg(LoopProgram, (
            "break create target.q 4",
            "break condition 1 i == 3",
            "break create target.q 4",
            "break log 2 i={i} total={total}",
            # negative: an invalid hit condition
            "break hitcondition 2 often",
            "break list",
            "go run",
            "thread local i",
            # without its condition the breakpoint has no options and its hits are no longer counted; with a hit
            # condition, they are counted again from its next hit
            "break condition 1",
            "break hitcondition 1 1",
            "break list",
            "go run",
            "thread local i",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at the start of the program",
            "Breakpoint 1 created",
            "Breakpoint 2 created",
            "BREAKPOINT-HIT-CONDITION-ERROR",
            # the options of the breakpoints
            "condition: i == 3", "log: i={i} total={total}",
            # the logpoint writes its message at each hit, and the thread stops when the condition is true
            "i=0 total=0", "i=1 total=0", "i=2 total=1", "i=3 total=3",
            "Paused at breakpoint 1 at ", "integer i = 3",
            # the logpoint was hit four times
            "hitcondition: 1", "log: i={i} total={total} hits: 4",
            "i=4 total=6",
            "Paused at breakpoint 1 at ", "integer i = 4",
            "total: 10",
            "Thread 2 ended",
        ));

        # hit conditions for the first hits (#5568): a logpoint that logs only its first two hits, and a breakpoint
        # that stops only at its first hit
        res = runQdbg(LoopProgram, (
            "break create target.q 4",
            "break log 1 first i={i}",
            "break hitcondition 1 <=2",
            "break create target.q 4",
            "break hitcondition 2 < 2",
            # negative: an operator without a number and a reversed operator are refused
            "break hitcondition 2 <",
            "break hitcondition 2 =<3",
            "break list",
            "go run",
            "thread local i",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at the start of the program",
            "Breakpoint 1 created",
            "Breakpoint 2 created",
            "BREAKPOINT-HIT-CONDITION-ERROR",
            "BREAKPOINT-HIT-CONDITION-ERROR",
            # the invalid values did not change the hit condition
            "hitcondition: <=2", "log: first i={i}", "hitcondition: < 2",
            "first i=0",
            "Paused at breakpoint 2 at ", "integer i = 0",
            "first i=1",
            "total: 10",
            "Thread 2 ended",
        ));
        # the logpoint logs only its first two hits, and the breakpoint stops the thread once
        assertEq(2, (select res.out.split("\n"), $1 =~ /first i=[0-9]/).size(), res.out);
        assertEq(1, (select res.out.split("\n"), $1 =~ /^Paused at breakpoint 2 /).size(), res.out);
        assertNRegex("first i=[2-4]", res.out);
    }

    featureTest() {
        hash<auto> res = runQdbg(FeatureProgram, (
            # all exceptions stop threads by default
            "exception filter",
            "exception filter uncaught",
            "exception filter",
            # the statements of line 4 with their columns, counted in characters
            "stmt line 4",
            # breakpoints on the second and the third statement of line 4
            "break create target.q 4:20",
            "break create target.q 4:33",
            "go run",
            # a hash with its keys, an element, a key, and a variable that does not exist
            "thread var h",
            "thread var h.lines[1]",
            "thread var h{name}",
            "thread var nosuch",
            # an element set to the value of an expression
            "thread var h.lines[1] = 40 + 2",
            "go run",
            # the calls of "int y = g(g(2));", and a step into the outer one
            "thread targets",
            "go stepinto 2",
            "thread local x",
            # negative: a call that the statement does not have
            "go stepinto 9",
            # the caught exception does not stop the thread
            "go run",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "exceptions that stop threads: user, system, uncaught",
            "exceptions that stop threads: uncaught",
        ));
        assertInOrder(res.out, (
            "column 1", "column 18", "column 32",
            "Breakpoint 1 created", "Breakpoint 2 created",
            "Paused at breakpoint 1 at ",
            "h: hash<auto>", "name: string \"é\"", "lines: list<int>",
            "h.lines[1]: integer 2",
            "h{name}: string \"é\"",
            "no global variable \"nosuch\"",
            "h.lines[1] = integer 42",
            "Paused at breakpoint 2 at ",
            "1: g (target.q:4:42)", "2: g (target.q:4:40)",
            "Paused at ", "target.q:2", "integer x = 20",
            "the statement has no call",
            "10 200 [1, 42, 3]",
            "Paused at uncaught exception UNCAUGHT", "target.q:7",
            "Thread 2 ended",
        ));
        # the caught exception did not stop the thread
        assertFalse(res.out =~ /target\.q:5/, "the caught exception does not stop the thread");
    }

    # when the initial thread stops, the thread that it started stops, and they continue together
    stopAllTest() {
        hash<auto> res = runQdbg(ThreadProgram, (
            "options stopall set 1",
            # the other thread runs in its loop when the initial thread stops
            "break create target.q 7",
            "go run",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at the start of the program",
            # the thread that the program starts runs until the initial thread stops at the breakpoint
            "Thread 3 started",
            "Paused at breakpoint 1",
            "thread done",
            "Thread 2 ended",
        ));
        # the thread that the initial thread started stopped and continued with it
        list<string> tids = (res.out =~ x/Paused[^\n]*\(thread ([0-9]+)/g) ?? ();
        assertTrue((map {$1: True}, tids).size() >= 2, sprintf("%y", tids));
    }

    # the exception filter with the code of the caught exception stops only at that exception
    exceptionCodeTest() {
        hash<auto> res = runQdbg(FeatureProgram, (
            "exception filter CAUGHT",
            "exception filter",
            "go run",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "exceptions that stop threads: CAUGHT",
            "Paused at exception CAUGHT", "target.q:5",
            "Thread 2 ended",
        ));
        # the program ends with the uncaught exception, which it writes
        assertFalse(res.out =~ /Paused at uncaught exception/, "the uncaught exception does not stop the thread");
    }

    displayTest() {
        hash<auto> res = runQdbg(DisplayProgram, (
            "break create target.q 3:20",
            "break create target.q 6",
            "display a",
            "display a * 10",
            "display",
            "go run",
            # the call stack with the columns of the statement and of the call
            "bt",
            "go run",
            "undisplay 1",
            "go run",
            # negative: an expression that does not exist
            "undisplay 5",
            "undisplay",
            "go run",
            # the elements of a long list from an index, and the rest of them
            "thread var big from 240",
            "thread var big",
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        # the list of the expressions; the output of the command line has CR LF line ends
        assertRegex("(?m)^1: a\r?\n2: a \\* 10\r?$", res.out, "the list of the display expressions");
        assertInOrder(res.out, (
            # the expressions are shown at each stop
            "Paused at breakpoint 1 at ", "1: a = 0", "2: a * 10 = 0",
            # the frame of the caller is located at its call of f(), in "total += f(i);"
            "* 0  f() at ", "target.q:3:20", "  1  <top level> at ", "target.q:5:40",
            "Paused at breakpoint 1 at ", "1: a = 1", "2: a * 10 = 10",
            "Paused at breakpoint 1 at ", "1: a * 10 = 20",
            "there is no display expression 5",
            "Paused at breakpoint 2 at ", "target.q:6 (thread",
            "big: list<int> list (249)", "  240: integer 240", "  248: integer 248",
            "big: list<int> list (249)", "  0: integer 0", "  99: integer 99",
            "... 149 more (thread var big from 100)",
            "6\n",
        ));
        # no expression is shown after they were removed
        int last = res.out.find("target.q:6 (thread");
        assertFalse(res.out.substr(last) =~ /^1: a/m, "no display expression is shown");
    }

    #! runs qdbg-remote with the commands on its input for a debug server and returns its output and exit code
    private hash<auto> runRemote(int port, list<string> commands, *string token, *list<string> args) {
        TmpDir tmp("qore-qdbg-test-");
        File f();
        f.open2(tmp.path + "/commands", O_CREAT | O_WRONLY | O_TRUNC);
        f.write(commands.join("\n") + "\n");
        f.close();
        # no init file of the user; the answers of the server are waited for until they arrive or the connection ends,
        # with no time limit, as the server answers late under load
        hash<auto> res = runner.run(tmp.path, toolEnv(), (qore_exe, qdbg_remote, "-y", ".", "-n", "--no-color", "-w",
            "-1") + (token ? ("-H", "Authorization=Bearer " + token) : ()) + (args ?? ())
            + (sprintf("127.0.0.1:%d", port),), tmp.path + "/commands");
        string out = res.out;
        int rc = res.rc;
        out = (select out.split("\n"), $1 !~ /^warning: (AOT|binary) module/).join("\n");
        if (m_options.verbose > 1) {
            printf("%s\n", out);
        }
        return {"out": out, "rc": rc};
    }

    #! reads the standard output of a child until it has the text given, and returns what was read
    /** It waits as long as the child runs: a debugger tool writes its output after it has parsed its modules, which
        takes long under ThreadSanitizer or on a machine under load, so no time limit is a failure here; the time limit
        of the test's run ends a child that never writes the text, and the cleanup of the case ends the child (see
        DebugToolRunner).  A child that exits without the text fails the case at once, with its exit code and its
        standard error.
    */
    private string readStdoutUntil(DebugToolChild child, string what, string text) {
        Process p = child.p;
        string out = "";
        while (out.find(text) < 0) {
            # returns when the child writes, or when its standard output ends; readStdout() needs a time to return
            # without output, which is longer than the time limit of the test's run
            *string s = p.readStdout(65536, ReadOutputLimit);
            if (exists s) {
                out += s;
                continue;
            }
            # the standard output ended: wait bounded via shared DebugToolChild::waitBounded()
            child.waitBounded(DefaultWaitTimeout, what);
            # the output that the child wrote before it exited
            while (True) {
                *string rest = p.readStdout(65536, 0);
                if (!exists rest) {
                    break;
                }
                out += rest;
            }
            if (out.find(text) >= 0) {
                break;
            }
            throw "TEST-ERROR", sprintf("%s exited with code %d without %y on its standard output; stdout: %y; "
                "stderr: %y", what, p.exitCode(), text, out, p.readStderr(65536, 0) ?? "");
        }
        return out;
    }

    #! starts qdbg-server with a program in a folder and returns the process and its port
    private hash<auto> startServer(string dir, string program) {
        File f();
        f.open2(dir + "/target.q", O_CREAT | O_WRONLY | O_TRUNC);
        f.write(program);
        f.close();
        DebugToolChild child = runner.start(qore_exe, (qdbg_server, "target.q"), dir, toolEnv() + {
            "QDBG_SERVER_TOKEN": "s3cret",
        });
        on_error child.end();
        Process server = child.p;
        string line = readStdoutUntil(child, "the debug server", "\n");
        return {"child": child, "server": server, "port": (line =~ x/listening on port ([0-9]+)/)[0].toInt()};
    }

    # JSON output of qdbg-remote: the connection, the result of each command, the output of the program of the
    # server, and the time that a command waits for a thread to pause
    remoteJsonTest() {
        TmpDir tmp("qore-qdbg-test-");
        hash<auto> sh = startServer(tmp.path, "%modern\nprintf(\"start\\n\");\nint n = 0;\nwhile (True) {\n"
            "    ++n;\n}\n");
        DebugToolChild server_child = sh.child;
        on_exit server_child.end();
        Process server = sh.server;
        hash<auto> res = runRemote(sh.port, ("options waittimeout", "go", "kill", "quit"), "s3cret",
            ("--json", "--wait-timeout=300", PauseBound));
        assertEq(0, res.rc, res.out);
        assertNoMissedPause(res.out);
        list<hash<auto>> objs = parseJsonLines(res.out);
        assertEq("connected", objs[0].type);
        assertEq(sprintf("ws://127.0.0.1:%d", sh.port), objs[0].url);
        list<hash<auto>> results = select objs, $1.type == "result";
        assertEq(("options waittimeout", "go", "kill", "quit"), map $1.command, results);
        assertEq("wait timeout: 300 ms\n", results[0].output);
        assertTrue(results[1].timedOut);
        # the output of the program of the server
        assertEq("start\n", (map $1.text, objs, $1.type == "output" && $1.category == "stdout").join(""));
        assertTrue((select objs, $1.type == "event" && $1.text =~ /^Paused at target.q:/).size() > 0);
        # the debug server ends with its program
        server_child.waitBounded(DefaultWaitTimeout, "the debug server");
        assertEq(0, server.exitCode(), "the debug server ends with its program: "
            + (server.readStderr(65536, 0) ?? ""));
    }

    #! sends SIGTERM to a process
    private sendTerm(Process p) {
        string out = backquote(sprintf("kill -TERM %d 2>&1", p.id()));
        assertEq("", out);
    }

    # SIGTERM ends qdbg and the program that it debugs, also while a command waits for a thread to pause; it ends
    # qdbg-remote, and the program of the debug server continues
    signalTest() {
        TmpDir tmp("qore-qdbg-test-");
        string path = tmp.path + "/target.q";
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("%modern\nint n = 0;\nwhile (True) {\n    ++n;\n}\n");
        f.close();
        DebugToolChild qdbg_child = runner.start(qore_exe, (qdbg, "-n", "-y", ".", "--no-color", "target.q"), tmp.path,
            toolEnv());
        on_exit qdbg_child.end();
        Process p = qdbg_child.p;
        # the command waits for a thread to pause, which it does not
        p.write("go\n");
        readStdoutUntil(qdbg_child, "qdbg", "Thread 2 continues");
        sendTerm(p);
        # qdbg ends within the bounded wait
        qdbg_child.waitBounded(DefaultWaitTimeout, "qdbg");
        assertEq(128 + SIGTERM, p.exitCode(), p.readStderr(65536, 0) ?? "");

        # qdbg-remote ends, and the program of the debug server continues; it does not end by itself, so the server is
        # still running however fast the program runs when it is no longer debugged
        hash<auto> sh = startServer(tmp.path, "%modern\nQueue q();\nq.get();\n");
        DebugToolChild server_child = sh.child;
        on_exit server_child.end();
        Process server = sh.server;
        DebugToolChild remote_child = runner.start(qore_exe, (qdbg_remote, "-n", "-y", ".", "--no-color", "-w", "-1",
            "-H", "Authorization=Bearer s3cret", sprintf("127.0.0.1:%d", sh.port)), tmp.path, toolEnv());
        on_exit remote_child.end();
        Process r = remote_child.p;
        readStdoutUntil(remote_child, "qdbg-remote", "connected to debug server");
        if (HAVE_SIGNAL_HANDLING) {
            r.sendSignal(SIGUSR1);
            string dump_err = "";
            date deadline = now_us() + 10s;
            while (dump_err.find("=== end qdbg-remote SIGUSR1 ===") < 0) {
                timeout rem = deadline - now_us();
                if (rem <= 0ms) {
                    break;
                }
                *string chunk = r.readStderr(65536, rem);
                if (!exists chunk) {
                    break;
                }
                dump_err += chunk;
            }
            assertRegex("=== qdbg-remote SIGUSR1 thread call stacks", dump_err,
                "qdbg-remote dumps thread call stacks on SIGUSR1");
            assertTrue(r.running(), "qdbg-remote stays alive after SIGUSR1 stack dump");
        }
        sendTerm(r);
        # qdbg-remote ends within the bounded wait
        remote_child.waitBounded(DefaultWaitTimeout, "qdbg-remote");
        assertEq(128 + SIGTERM, r.exitCode(), r.readStderr(65536, 0) ?? "");
        assertTrue(server.running(), "the debug server continues");
    }

    # qdbg-remote processes each command of a script at the stop that it is written for, as qdbg does, with a debug
    # server that requires a token
    remoteTest() {
        TmpDir tmp("qore-qdbg-test-");
        hash<auto> sh = startServer(tmp.path, LoopProgram);
        DebugToolChild server_child = sh.child;
        on_exit server_child.end();
        Process server = sh.server;
        int port = sh.port;
        File f();

        # negative: no token and a wrong token
        hash<auto> res = runRemote(port, ("quit",));
        assertNeq(0, res.rc);
        assertRegex("401", res.out);
        res = runRemote(port, ("quit",), "wrong");
        assertNeq(0, res.rc);

        # the thread of the program that the server holds at its start is the current thread; the breakpoint is set by
        # a file of commands of the start
        string cmd_file = tmp.path + "/start.cmds";
        f.open2(cmd_file, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("# the breakpoint of the loop\nbreak create target.q 4\nbreak condition 1 i == 2\n");
        f.close();
        res = runRemote(port, (
            "display total",
            "go run",
            "thread local i",
            "thread var total",
            "go run",
            "quit",
        ), "s3cret", ("-x", cmd_file));
        assertEq(0, res.rc, res.out);
        assertInOrder(res.out, (
            "connected to debug server",
            "Breakpoint 1 created",
            # the command that resumes the thread returns when it stops at the breakpoint
            "Paused at breakpoint 1 at ",
            "1: total = 1",
            "integer i = 2",
            "total: integer 1",
            "total: 10",
            # the TIDs of the server are not those of a qdbg process
            "Thread ", " ended",
        ));
        # the acknowledgements of commands are not shown
        assertFalse(res.out =~ /"ok"/, "no acknowledgement is shown");

        server.write("end\n");
        server_child.waitBounded(DefaultWaitTimeout, "the debug server");
        assertEq(0, server.exitCode(), "the debug server ends: " + (server.readStderr(65536, 0) ?? ""));
    }

    threadCommandTest() {
        hash<auto> res = runQdbg(Program, (
            "help thread",
            "thread set 2",
            "break create target.q 7",
            "break create target.q 8",
            # without a mode, the thread continues to the next breakpoint
            "go",
            "bt all",
            "thread list",
            # negative: a frame that the stack does not have
            "frame set 9",
            # the only call of the line, and its first statement
            "go stepinto",
            # out of the function, to the next statement of the caller
            "go untilreturn",
            "go",
            # negative: a frame of a thread that has ended
            "go",
            "frame set 0",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Subcommands; \"help thread <subcommand>\" shows the details of one:",
            "  set      Select the current thread.",
            "Thread 2 is now the current thread",
            "Paused at breakpoint 1 at ", "target.q:7",
            # the call stacks of all threads have no current frame
            "Call stack of thread 2:", "  0  <top level> at ", "target.q:7",
            "* thread 2 (", "), paused: <top level> at ", "target.q:7",
            "there is no frame 9; the frames are numbered from 0 to 0",
            "Paused at ", "target.q:3",
            # the thread pauses at the next statement of the caller, which shows the value that add() returned
            "Paused at ", "target.q:8", "add() returned 5", "8>: printf(",
            "total: 5",
            "Thread 2 ended",
            "there is no current thread",
        ));
        assertFalse(res.out =~ /RUNTIME-TYPE-ERROR|INVALID-MEMBER/, "no error of the debugger");
    }

    shortcutTest() {
        hash<auto> res = runQdbg(Program, (
            "break create target.q 3",
            "c",
            "locals",
            "print a + b",
            "n",
            "finish",
            "s",
            "continue",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at breakpoint 1 at ", "target.q:3",
            # the local variables with their values
            "integer b = 3", "integer a = 2",
            "integer a + b = 5",
            "Paused at ", "target.q:4",
            "Paused at ", "target.q:8", "add() returned 5",
            "total: 5",
            "Thread 2 ended",
        ));
        # the shortcuts are listed with the commands
        res = runQdbg(Program, ("help", "quit"));
        assertInOrder(res.out, ("continue (c) ", "finish ", "locals ", "next (n) ", "print ", "step (s) "));
    }

    #! the jump command: a forward jump over a declaration is refused, a jump to the declaration skips line 3
    jumpTest() {
        hash<auto> res = runQdbg(JumpProgram, (
            "break create target.q 3",
            "c",
            "jump targets 5",
            "jump 5",
            "jump 4",
            "c",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at breakpoint 1 at ", "target.q:3",
            "line 5", "refused: a forward jump over the declaration of a local variable is not supported",
            "cannot jump to line 5: a forward jump over the declaration of a local variable is not supported",
            "the thread continues at statement #",
            "c 5",
        ));
        assertFalse(res.out =~ /^b$/m, "line 3 did not run");
    }

    #! writes a file of commands and returns its path
    private string writeCommands(TmpDir tmp, string name, list<string> lines) {
        string path = tmp.path + "/" + name;
        File f();
        f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(lines.join("\n") + "\n");
        return path;
    }

    commandFileTest() {
        TmpDir tmp("qore-qdbg-test-");
        # the init file in the home folder
        writeCommands(tmp, ".qdbginit", ("# comment", "", "break create target.q 3", "display a"));
        hash<auto> res = runQdbg(Program, ("c", "quit"), NOTHING, tmp.path);
        assertEq(0, res.rc);
        assertInOrder(res.out, ("Breakpoint 1 created at ", "Paused at breakpoint 1 at ", "target.q:3", "1: a = 2"));
        # -n: no init file
        res = runQdbg(Program, ("c", "quit"), ("-n",), tmp.path);
        assertFalse(res.out =~ /Breakpoint 1/, "no init file with -n");
        assertRegex("total: 5", res.out);

        # -i instead of the init file of the home folder, then -x files in their order; a command that fails ends its
        # file, and the next file is run
        string init = writeCommands(tmp, "init.cmds", ("break create target.q 8",));
        string x1 = writeCommands(tmp, "x1.cmds", ("c", "nosuch", "print 1"));
        string x2 = writeCommands(tmp, "x2.cmds", ("print total + 1",));
        res = runQdbg(Program, ("print 2", "quit"), ("-i", init, "-x", x1, "-x", x2), tmp.path);
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Breakpoint 1 created at ", "target.q:8",
            "Paused at breakpoint 1 at ",
            "\"nosuch\": Unknown command",
            "Error: " + x1 + ":2: the command failed, so the rest of the file is not run",
            "integer total + 1 = 6",
            "integer 2 = 2",
        ));
        assertFalse(res.out =~ /integer 1 = 1/, "the rest of a file after a command that fails is not run");

        # the script command: a file that fails in a file that runs it is shown once, and quit in a file ends the
        # debugger
        string bad = writeCommands(tmp, "bad.cmds", ("nosuch",));
        string outer = writeCommands(tmp, "outer.cmds", ("script " + bad, "print 9"));
        string quit = writeCommands(tmp, "quit.cmds", ("print 3", "quit", "print 4"));
        string itself = writeCommands(tmp, "self.cmds", ("script " + tmp.path + "/self.cmds",));
        res = runQdbg(Program, ("script " + outer, "print 7", "script " + itself, "script", "script " + tmp.path +
            "/nosuch.cmds", "script " + quit, "print 8"));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Error: " + bad + ":1: the command failed",
            "integer 7 = 7",
            "more than 16 files of commands run one another",
            "Error: " + itself + ":1: the command failed",
            "Error: the name of the file is missing: script <file>",
            "Error: cannot read the commands of ",
            "integer 3 = 3",
        ));
        assertEq(1, (res.out =~ x/(the command failed)/g).size() - 1, "each failure of a file is shown once");
        assertFalse(res.out =~ /integer (4|8|9) = /, "the commands after a failure or quit are not run");
    }

    # an expression or a text is used as it is written, with its quotes and spaces, and NOTHING and NULL are written
    # as in Qore
    expressionTextTest() {
        hash<auto> res = runQdbg(Program, (
            "eval sprintf(\"%s-%s\", \"x\", \"y  z\")",
            "print 'a  b' + \"!\"",
            "print {\"n\": NOTHING, \"u\": NULL}",
            # a logpoint, which does not stop the thread, and a breakpoint at the top level
            "break create target.q 3",
            "break log 1 a=\"{a}\"  b={b}",
            "break list",
            "break create target.q 8",
            "c",
            "display \"<\" + total + \">\"",
            "thread var h.name = \"s  t\"",
            # a variable with a type accepts a value of the type, as an assignment in the code does
            "thread var total = \"x\"",
            "thread var total = 9",
            "thread local total",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "= \"x-y  z\"",
            "= \"a  b!\"",
            "  n: NOTHING", "  u: NULL",
            "log: a=\"{a}\"  b={b}",
            "a=\"2\"  b=3",
            "1: \"<\" + total + \">\" = \"<5>\"",
            "h.name = string \"s  t\"",
            "Error: <API assignment> expects type 'int', but got type 'string' instead (RUNTIME-TYPE-ERROR)",
            "total = integer 9",
            "integer total = 9",
        ));
        # the local variable that has no value yet is shown with its declared type
        res = runQdbg(Program, ("break create target.q 3", "c", "thread local sum", "quit"));
        assertRegex("int sum = NOTHING \\(declared but not assigned\\)", res.out);
    }

    sessionFileTest() {
        TmpDir tmp("qore-qdbg-test-");
        string session = tmp.path + "/session.yaml";
        hash<auto> res = runQdbg(Program, (
            "break create target.q 3",
            "display a",
            "exception filter uncaught",
            "options stopall set 1",
            "session save " + session,
            # negative: no file name
            "session save",
            "session load",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "The session is saved to ",
            "Error: the name of the file is missing: session save <file>",
            "Error: the name of the file is missing: session load <file>",
        ));
        # the breakpoint and the settings are loaded with -s
        res = runQdbg(Program, ("break list", "display", "exception filter", "options stopall", "c", "quit"),
            ("-s", session));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "target.q:3",
            "1: a",
            "exceptions that stop threads: uncaught",
            "stop all threads: 1",
            "Paused at breakpoint", "target.q:3", "1: a = 2",
        ));
        # negative: a file that is not a session file
        string not_session = writeCommands(tmp, "x.cmds", ("print 1",));
        res = runQdbg(Program, ("session load " + not_session, "quit"));
        assertRegex("is not a session file of the debugger", res.out);
    }

    frameKillTest() {
        hash<auto> res = runQdbg(Program, (
            "break create target.q 3",
            "display nosuch",
            "c",
            # the frame of the call of add(), and back
            "up",
            "down",
            # negative: no frame further down or up, and an invalid number of frames
            "down",
            "up 5",
            "up x",
            "frame set 1",
            "b target.q 8",
            "c",
            # the program ends before line 8 prints its output
            "kill",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Breakpoint 1 created at ",
            "Paused at breakpoint 1 at ", "target.q:3",
            # a display expression that cannot be evaluated in the frame
            "1: nosuch: cannot be shown: ",
            "Frame 1: <top level> at ", "target.q:7:1", "7>: int total = add(2, 3);",
            "Frame 0: add() at ", "target.q:3", "3>:     int sum = a + b;",
            "Error: the current frame is the innermost frame",
            "Error: the call stack has no frame further up",
            "Error: expecting a number of frames; got \"x\"",
            "Frame 1: <top level> at ",
            "Breakpoint 2 created at ", "target.q:8",
            "Paused at breakpoint 2 at ", "target.q:8",
            "The program ended",
        ));
        assertFalse(res.out =~ /total: 5/, "the program ended before its output");
    }

    threadStartTest() {
        hash<auto> res = runQdbg(TwoThreadProgram, (
            "break create target.q 3",
            # the thread that the program starts runs, and pauses at the breakpoint; it becomes the current thread,
            # as the initial thread does not pause
            "c",
            "thread list",
            "bt all",
            "bt",
            # the initial thread pauses at the breakpoint while the thread still runs
            "c",
            # the command returns when the initial thread ends, which is not ordered with the end of the other thread
            "c",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at the start of the program (thread 2)",
            "Thread 3 started",
            "Paused at breakpoint 1 at ", "target.q:3 (thread 3, now the current thread)",
            "  thread 2 (", "), running: ",
            "* thread 3 (", "), paused: add() at ", "target.q:3",
            "Call stack of thread 2:",
            "Call stack of thread 3:", "  0  add() at ", "  1  <anonymous closure>() at ", "target.q:7",
            "Call stack of thread 3:", "* 0  add() at ",
            "Paused at breakpoint 1 at ", "target.q:3 (thread 2, now the current thread)",
            "total: 5",
            "Thread 2 ended",
        ));
        # the thread of the command line of the debugger is not shown, nor does a thread pause when it starts or
        # when its code ends
        assertFalse(res.out =~ /thread 1 |DebugProgramControl|Paused at the start of the program \(thread 3/);

        # a command that resumes a thread returns when the thread ends, also while another thread runs: no thread is
        # paused then, so there is no current thread for the next command; a script can therefore rely on the pause of
        # another thread only if that thread pauses before the resumed thread can end
        res = runQdbg(ThreadEndProgram, (
            "break create target.q 3",
            "c",
            "c",
            "c",
            "quit kill",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at breakpoint 1 at ", "target.q:3 (thread 3, now the current thread)",
            "Thread 3 continues",
            "Thread 3 ended",
            "there is no current thread",
            "Thread 2 ended",
            "The program ended",
        ));
    }

    helpTest() {
        hash<auto> res = runQdbg(Program, (
            "help",
            "help thread set",
            "help go",
            # negative: an unknown command, a missing file name and lines without statements
            "help nosuch",
            "history load",
            "break create target.q 1",
            "break create 1",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Commands; \"help <command>\" shows the details of one:",
            "  break ", "Commands for breakpoints, which pause the program when it reaches them.",
            "  go ", "Resume the current thread.",
            "Quick start:", "break create <line>",
            "thread set: Select the current thread.", "Usage: thread set <thread>",
            "go: Resume the current thread.", "  go step ", "run to the next line",
            "nosuch: unknown command; try \"help\"",
            "Error: the name of the file is missing: history load <file>",
            "Error: there is no statement on line 1 of \"target.q\" where the program can pause "
                "(PROGRAM-STATEMENT-ERROR)",
            "Error: there is no statement on line 1 where the program can pause (PROGRAM-STATEMENT-ERROR)",
        ));
        # each command of the list has a description
        *list<*string> m = (res.out =~ x/shows the details of one:\r?\n(.*?)\r?\n\r?\nQuick start:/s);
        assertEq(1, m.size());
        list<string> lines = m[0].split("\n");
        assertGt(15, lines.size());
        foreach string line in (lines) {
            assertRegex("^  [a-z]+( \\([a-z, ]+\\))? +[A-Z][^\\r]+\\.\\r?$", line);
        }
        # without the full information of exceptions, the codes of commands are not shown
        assertFalse(res.out =~ /DEBUG-COMMAND/);
    }

    timeZoneTest() {
        string program = "%modern\nprintf(\"offset: %d\\n\", TimeZone::get().UTCOffset());\n";
        hash<auto> res = runQdbg(program, ("go", "quit"), ("-z", "+01:30"));
        assertEq(0, res.rc);
        assertRegex("offset: 5400\\b", res.out);
        res = runQdbg(program, ("go", "quit"), ("-z", "-05:00"));
        assertRegex("offset: -18000\\b", res.out);
        res = runQdbg(program, ("go", "quit"), ("-z", "Etc/GMT-2"));
        assertRegex("offset: 7200\\b", res.out);
        # negative: an offset that is not valid
        res = runQdbg(program, ("go", "quit"), ("-z", "+1"));
        assertRegex("\"\\+1\" is not a valid UTC offset", res.out);
        assertFalse(res.out =~ /offset: /);
    }

    #! runs a debugger tool with arguments and returns its output and exit code
    private hash<auto> runTool(string tool, list<string> args) {
        hash<auto> res = runner.run(getcwd(), toolEnv(), (qore_exe, tool) + args);
        string out = res.out;
        int rc = res.rc;
        out = (select out.split("\n"), $1 !~ /^warning: (AOT|binary) module/).join("\n");
        return {"out": out, "rc": rc};
    }

    usageTest() {
        hash<auto> res = runTool(qdbg, ("-h",));
        assertRegex("usage: qdbg \\[options\\]", res.out);
        assertRegex("-z, --time-zone=zone +the time zone of the script", res.out);
        assertRegex("Type \"help\" at the prompt", res.out);
        res = runTool(qdbg_remote, ("-h",));
        assertRegex("usage: qdbg-remote \\[options\\] <url>", res.out);
        # the default response timeout in milliseconds
        assertRegex("milliseconds; the default is 1500", res.out);
        res = runTool(qdbg_server, ("-h",));
        assertRegex("-k, --token-file=<file>", res.out);
        assertRegex("should require a token", res.out);
        res = runTool(qdbg_vsc_adapter, ("-h",));
        assertRegex("-X, --execute=pgmlist", res.out);
        assertRegex("milliseconds; the default is 1500", res.out);
        assertRegex("UTC offset, such as \\+01:00", res.out);
        # negative: qdbg-remote without a URL
        res = runTool(qdbg_remote, ());
        assertNeq(0, res.rc);
        assertRegex("the URL of the debug server is missing", res.out);
    }

    startupErrorTest() {
        string file = tmp_location() + "/no-such-dir-qdbg/target.q";
        hash<auto> res = runTool(qdbg, (file,));
        assertNeq(0, res.rc);
        assertRegex("^qdbg: error: cannot open .*no-such-dir-qdbg/target.q.* \\(FILE-OPEN2-ERROR\\)", res.out);
        # the error is shown although the output of the server is captured for its clients
        res = runTool(qdbg_server, (file,));
        assertNeq(0, res.rc);
        assertRegex("qdbg-server: error: cannot open .*no-such-dir-qdbg/target.q.* \\(FILE-OPEN2-ERROR\\)", res.out);
        # with -v, the call stack of the error is shown
        res = runTool(qdbg, ("-v", file));
        assertNeq(0, res.rc);
        assertRegex("called at", res.out);
    }

    # an exception that matches a common pitfall is shown with a hint, and a variable that was declared but not
    # assigned is shown as such
    trapHintTest() {
        # the unassigned value is deliberate: its run-time handling is tested; "sub f() { *int src;" is on one line
        # so that the read stays on line 4
        hash<auto> res = runQdbg("%modern\n%no-strict-parse-errors\nsub f() { *int src;\n    int count = src;\n"
            "    printf(\"%d\\n\", count);\n}\nf();\n", (
            "exception filter uncaught",
            "go run",
            "thread local count",
            "thread local src",
            "locals",
            "go run",
            "quit",
        ));
        assertInOrder(res.out, (
            "Paused at uncaught exception RUNTIME-TYPE-ERROR: <lvalue> expects type 'int', but got no value instead",
            "target.q:4",
            "hint (NO-VALUE-FOR-TYPE): a value of this type is required",
            "  - assign the variable before it is read",
            "int count = NOTHING (declared but not assigned)",
            "nothing src = NOTHING",
        ));
        # the locals command shows the variable as declared but not assigned too
        assertEq(2, (res.out =~ x/(int count = NOTHING \(declared but not assigned\))/g).size(), res.out);
    }

    #! returns the objects of JSON output; each line of the output is one
    private list<hash<auto>> parseJsonLines(string out) {
        list<hash<auto>> rv = ();
        foreach string line in (out.split("\n")) {
            if (line.val()) {
                auto v = parse_json(line);
                assertEq(NT_HASH, v.typeCode(), sprintf("a line of JSON output: %y", line));
                push rv, v;
            }
        }
        return rv;
    }

    # each command gives a result object, and events and the output of the program are objects of their own
    jsonOutputTest() {
        hash<auto> res = runQdbg(Program, (
            "break create target.q 3",
            "go",
            "thread local sum",
            "nosuchcommand",
            "",
            "go",
            "quit",
        ), ("--json",));
        assertEq(0, res.rc);
        list<hash<auto>> objs = parseJsonLines(res.out);
        # the results of the commands in the order of the commands; an empty line is not a command
        list<hash<auto>> results = select objs, $1.type == "result";
        assertEq(("break create target.q 3", "go", "thread local sum", "nosuchcommand", "go", "quit"),
            map $1.command, results);
        assertEq((True, True, True, False, True, True), map $1.ok, results);
        assertEq("int sum = NOTHING (declared but not assigned)\n", results[2].output);
        assertEq("\"nosuchcommand\": unknown command", results[3].error);
        assertTrue(results[5].quit);
        assertFalse(results[1].hasKey("timedOut"));

        # the stops, with their text and data, and the output of the program, which is not written as it is
        list<hash<auto>> stops = select objs, $1.type == "event" && $1.event == "interrupt";
        assertEq("Paused at the start of the program", stops[0].text.substr(0, 34));
        assertEq("attach", stops[0].data.func);
        assertRegex("^Paused at breakpoint 1 at target.q:3", stops[1].text);
        assertEq(3, stops[1].data.line);
        assertEq(1, stops[1].data.bkptid);
        assertFalse(stops[1].data.hasKey("localvars"));
        list<hash<auto>> output = select objs, $1.type == "output";
        assertEq("total: 5 {name: \"invoice\", lines: [1, 2, 3]}\n", (map $1.text, output).join(""));
        assertEq(("stdout",), keys (map {$1.category: True}, output));
        # the end of the program
        assertEq(1, (select objs, $1.type == "end" && !$1.hasKey("exception")).size());
        # the end of the code of the run is not an event object (qore#9438)
        assertEq((), select objs, $1.type == "event" && $1.event == "exit");
        # the stop at the breakpoint comes before the result of the command that resumed the thread
        int stop_pos = (map $#, objs, $1.type == "event" && $1.text =~ /^Paused at breakpoint/)[0];
        int go_pos = (map $#, objs, $1.type == "result" && $1.command == "go")[0];
        assertLt(go_pos, stop_pos);
    }

    # the stop at an exception gives the hint of a common pitfall
    jsonExceptionTest() {
        # the unassigned value is deliberate: its run-time handling is tested
        hash<auto> res = runQdbg("%modern\n%no-strict-parse-errors\nsub f() {\n    *int src;\n    int count = src;\n}\n"
            "f();\n", (
            "exception filter uncaught",
            "go",
            "go",
            "quit",
        ), ("--json",));
        list<hash<auto>> objs = parseJsonLines(res.out);
        *hash<auto> stop = (select objs, $1.type == "event" && $1.data.func == "exception")[0];
        assertEq("RUNTIME-TYPE-ERROR", stop.data.exception.err);
        assertEq("NO-VALUE-FOR-TYPE", stop.data.exception.arg.id);
        assertRegex("^hint \\(NO-VALUE-FOR-TYPE\\): ", stop.hint);
        # the exception that ends the program is given with its end, which is the last object of the program
        hash<auto> end = (select objs, $1.type == "end")[0];
        assertEq("RUNTIME-TYPE-ERROR", end.exception.err);
        assertEq("NO-VALUE-FOR-TYPE", end.exception.arg.id);
        assertRegex("hint \\(NO-VALUE-FOR-TYPE\\)", end.exception.text);
        assertFalse(end.exception.hasKey("callstack"));
    }

    # a thread that runs the code of the debugger, as for a logpoint, is paused at its next statement; the debugger
    # reports the ends of all threads of the program that it ends
    threadEndTest() {
        string program = "%modern\n"                     # 1
            "sub work(int w) {\n"                         # 2
            # no thread reaches the loop before all of them have started, so each stop is of a program with all of its
            # threads, whichever thread stops and however slowly a thread starts
            "    int n = 0; started.dec(); started.waitForZero();\n"  # 3
            "    while (True) {\n"                        # 4
            "        ++n;\n"                              # 5
            "        usleep(1ms);\n"                      # 6
            "    }\n"                                     # 7
            "}\n"                                         # 8
            "our Counter started(3); background work(1);\n"  # 9
            "background work(2);\n"                       # 10
            "work(0);\n";                                 # 11
        hash<auto> res = runQdbg(program, (
            "break create target.q 6",
            "break log 1 w{w} n{n}",
            "go",
            "thread list",
            "kill",
            "quit",
        ), ("--wait-timeout=300", PauseBound));
        assertEq(0, res.rc);
        assertNoMissedPause(res.out);
        # the output of qdbg ends lines with \r\n
        assertRegex("\nw[0-2] n[0-9]+\r?\n", res.out);
        assertInOrder(res.out, (
            "No thread paused within 300 ms; pausing the program",
            "Paused at target.q:",
        ));
        # the threads paused in the loop of the function
        assertRegex("thread [0-9]+ \\(qore/[0-9]+\\), paused: work\\(\\) at target.q:[3-6]", res.out);

        # all threads stop at the breakpoint; kill reports the end of each of them before the end of the program
        for (int i = 0; i < 3; ++i) {
            res = runQdbg(program, ("break create target.q 6", "go", "go", "go", "kill", "quit"),
                ("--wait-timeout=60000",));
            assertEq(0, res.rc);
            # each go ends with a stop at the breakpoint: the thread that it resumes stops there again; the time of the
            # wait is only a limit for a failure
            assertFalse(res.out =~ /No thread paused within/, res.out);
            assertGe(3, (res.out =~ x/(Paused at breakpoint 1 at target.q:6)/g).size(), res.out);
            *list<string> ends = (res.out =~ x/(Thread [0-9]+ ended|The program ended)/g);
            assertEq(4, ends.size(), res.out);
            assertEq("The program ended", ends.last(), res.out);
            # the threads that the debugger cancelled end without an error
            assertFalse(res.out =~ /THREAD-CANCELLED|unhandled QORE/, res.out);
        }

        # without a debugger, a thread that is cancelled reports the exception that ends it
        TmpDir tmp("qore-qdbg-test-");
        File f();
        string script = tmp.path + "/cancel.q";
        f.open2(script, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("%modern\nCounter c(1);\nint tid = background c.waitForZero();\ncancel_thread(tid, \"stop\");\n");
        f.close();
        hash<auto> r = runTool(script, ());
        assertRegex("unhandled QORE .*\nTHREAD-CANCELLED: .*stop", r.out);
    }

    # a pause stops at a statement, not at a block, so that the next step goes on to another line
    pauseBlockTest() {
        string program = "%modern\n"             # 1
            "int n = 0;\n"                        # 2
            "while (True) {\n"                    # 3
            "    if (n > 2) {\n"                  # 4
            "        n = 0;\n"                    # 5
            "        continue;\n"                 # 6
            "    }\n"                             # 7
            "    ++n;\n"                          # 8
            "}\n";                                # 9
        for (int i = 0; i < 5; ++i) {
            hash<auto> res = runQdbg(program, ("c", "s", "kill", "quit"), ("--json", "--wait-timeout=100", PauseBound));
            assertNoMissedPause(res.out);
            list<hash<auto>> stops = select parseJsonLines(res.out), $1.type == "event" && $1.event == "interrupt"
                && $1.data.func == "step";
            assertEq(2, stops.size(), res.out);
            # the pause, at a statement, which has a column
            assertTrue(stops[0].data.pause, res.out);
            assertTrue(exists stops[0].data.column, res.out);
            assertNeq(stops[0].data.line, stops[1].data.line, res.out);
        }
        # a thread in an empty block of a loop is paused at the block
        hash<auto> res = runQdbg("%modern\nwhile (True);\n", ("c", "kill", "quit"), ("--wait-timeout=100", PauseBound));
        assertNoMissedPause(res.out);
        assertInOrder(res.out, ("No thread paused within 100 ms; pausing the program", "Paused at target.q:2"));

        # the messages of logpoints give their thread and breakpoint
        res = runQdbg(LoopProgram, ("break create target.q 4", "break log 1 i={i}", "c", "quit"), ("--json",));
        list<hash<auto>> logs = select parseJsonLines(res.out), $1.type == "output" && $1.category == "console";
        assertEq(("i=0\n", "i=1\n", "i=2\n", "i=3\n", "i=4\n"), map $1.text, logs);
        assertEq(("1",), keys (map {$1.breakpoint: True}, logs));
        assertEq(1, (map {$1.tid: True}, logs).size());
        # the output of the program does not
        hash<auto> out = (select parseJsonLines(res.out), $1.type == "output" && $1.category == "stdout")[0];
        assertFalse(out.hasKey("tid"));
    }

    # a command that resumes a thread waits for it to pause only as long as the wait timeout; then the program is
    # paused, also when no thread can pause
    waitTimeoutTest() {
        string loop = "%modern\nint n = 0;\nwhile (True) {\n    ++n;\n}\n";
        hash<auto> res = runQdbg(loop, (
            "options waittimeout",
            "go",
            "thread local n",
            "options waittimeout set 0",
            "options waittimeout",
            "kill",
            "quit",
        ), ("--wait-timeout=300", PauseBound));
        assertEq(0, res.rc);
        assertNoMissedPause(res.out);
        assertInOrder(res.out, (
            "wait timeout: 300 ms",
            "No thread paused within 300 ms; pausing the program",
            "Paused at target.q:",
            "integer n = ",
            "wait timeout: 0 ms",
        ));

        # with JSON output, the result of the command tells that its time passed
        res = runQdbg(loop, ("go", "kill", "quit"), ("--json", "--wait-timeout=300", PauseBound));
        assertNoMissedPause(res.out);
        list<hash<auto>> objs = parseJsonLines(res.out);
        hash<auto> go = (select objs, $1.type == "result" && $1.command == "go")[0];
        assertTrue(go.timedOut);
        assertTrue(go.ok);
        assertEq("No thread paused within 300 ms; pausing the program\n", go.output);
        # the program paused before the result
        assertTrue((select objs, $1.type == "event" && $1.text =~ /^Paused at target.q:/).size() > 0);
        # the debugger ended the program
        assertEq({"type": "end", "terminated": True}, (select objs, $1.type == "end")[0]);

        # a thread that waits cannot pause until it continues
        res = runQdbg("%modern\nQueue q();\nq.get();\n", ("go", "kill", "quit"), ("--wait-timeout=300",));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "No thread paused within 300 ms; pausing the program",
            "No thread paused within 300 ms after the request; a thread that waits, as for a lock or I/O, pauses "
                "when it continues",
        ));
        assertFalse(res.out =~ /Paused at target/, res.out);

        # the wait for the pause has its own time
        res = runQdbg("%modern\nQueue q();\nq.get();\n", ("go", "kill", "quit"), ("--wait-timeout=300",
            "--pause-timeout=50"));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "No thread paused within 300 ms; pausing the program",
            "No thread paused within 50 ms after the request",
        ));

        # the wait timeout does not limit the start of the program: the first command has its program and thread
        res = runQdbg(Program, ("thread list", "go", "quit"), ("--wait-timeout=1", PauseBound));
        assertEq(0, res.rc);
        assertNoMissedPause(res.out);
        assertInOrder(res.out, ("Paused at the start of the program", "thread "));
        assertFalse(res.out =~ /there is no current/, res.out);

        # the wait for the start ends also for a program that ends at once, raises an exception or does not parse
        res = runQdbg("%modern\nexit(3);\n", ("go", "quit"), ("--wait-timeout=1", PauseBound));
        assertEq(3, res.rc, res.out);
        assertNoMissedPause(res.out);
        # the thread stops at the exception at about the time that passes: a stop just after the time, before the
        # pause is requested, ends the wait as well, as the thread does not pause again; run more than once, as the
        # order of the two is a matter of timing
        for (int i = 0; i < 10; ++i) {
            res = runQdbg("%modern\nthrow \"EARLY-ERROR\";\n", ("go", "go", "quit"), ("--wait-timeout=1", PauseBound));
            assertRegex("EARLY-ERROR", res.out);
            assertFalse(res.out =~ /there is no current program/, res.out);
            assertNoMissedPause(res.out);
        }
        res = runQdbg("%modern\nint x = ;\n", ("quit",), ("--wait-timeout=1", PauseBound));
        assertNeq(0, res.rc, res.out);
        assertRegex("PARSE", res.out);

        # negative: a negative wait timeout and pause timeout
        res = runQdbg(loop, ("quit",), ("--wait-timeout=-1",));
        assertNeq(0, res.rc);
        assertRegex("the wait timeout cannot be negative: -1", res.out);
        res = runQdbg(loop, ("quit",), ("--pause-timeout=-1",));
        assertNeq(0, res.rc);
        assertRegex("the pause timeout cannot be negative: -1", res.out);
    }

    # quit tells that a program continues without the debugger, and "quit kill" ends it first
    quitRunningTest() {
        # the program continues to its end, and qdbg ends with it
        hash<auto> res = runQdbg(Program, ("break create target.q 3", "go", "quit"));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at breakpoint 1",
            "The program continues without the debugger, and qdbg ends when the program ends; \"quit kill\" ends the "
                "program first",
            "total: 5",
        ));
        # a program that does not end is ended first
        string loop = "%modern\nint n = 0;\nwhile (True) {\n    ++n;\n}\n";
        res = runQdbg(loop, ("go", "quit kill"), ("--wait-timeout=200",));
        assertEq(0, res.rc);
        assertFalse(res.out =~ /continues without the debugger/, res.out);
        # without a program, quit says nothing
        res = runQdbg(Program, ("go", "quit"));
        assertEq(0, res.rc);
        assertFalse(res.out =~ /continues without the debugger/, res.out);
        # JSON output tells that the program continues
        res = runQdbg(Program, ("break create target.q 3", "go", "quit"), ("--json",));
        hash<auto> q = (select parseJsonLines(res.out), $1.type == "result" && $1.command == "quit")[0];
        assertTrue(q.quit);
        assertTrue(q.programRunning);
        # negative: an unknown argument does not end the debugger
        res = runQdbg(Program, ("quit now", "kill", "quit"));
        assertEq(0, res.rc);
        assertInOrder(res.out, ("unknown argument \"now\"; usage: quit [kill]",));
    }

    # a condition that cannot be parsed with the variables of its statement is refused when it is set
    conditionCheckTest() {
        hash<auto> res = runQdbg(Program, (
            "break create target.q 3",
            "break condition 1 a ===",
            "break condition 1 nosuchvar > 1",
            "break log 1 a={a} n={nosuchvar}",
            "break condition 1 a == 2 && b == 3",
            "break list",
            "go",
            "eval a",
            "go",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "invalid condition \"a ===\": ",
            "invalid condition \"nosuchvar > 1\": ",
            "invalid expression of the log message \"nosuchvar\": ",
            "condition: a == 2 && b == 3",
            "Paused at breakpoint 1",
            "= 2",
        ));
        assertFalse(res.out =~ /could not be checked/, res.out);
    }

    # top-level local variables have global scope: expressions and conditions in functions can refer to them, with the
    # values of the thread
    topLevelVarTest() {
        string program = "%modern\n"                                      # 1
            "int top = 5;\n"                                                # 2
            "sub f() {\n"                                                   # 3
            "    int a = (top ?? 0) + 1;\n"                                 # 4
            "    printf(\"a: %d\\n\", a);\n"                               # 5
            "}\n"                                                           # 6
            "f();\n"                                                        # 7
            "Counter c(1);\n"                                               # 8
            "background sub () { on_exit c.dec(); f(); }();\n"              # 9
            "c.waitForZero();\n";                                           # 10
        hash<auto> res = runQdbg(program, (
            "break create target.q 5",
            "break condition 1 top > 1 || !exists top",
            "go",
            "eval top * 2",
            "go",
            "eval top",
            "go",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, (
            "Paused at breakpoint 1",
            "= 10",
            "a: 6",
            "Paused at breakpoint 1",
            # the thread that the program started has its own value
            "top = NOTHING",
            "a: 1",
        ));
        assertFalse(res.out =~ /invalid condition|could not be checked/, res.out);
    }

    # a thread that continues when qdbg quits does not stop again, as at the end of the program
    quitTest() {
        hash<auto> res = runQdbg(FeatureProgram, (
            "go run",
            "quit",
        ));
        assertEq(0, res.rc);
        assertInOrder(res.out, ("Paused at exception CAUGHT",));
    }

    # a program that never attaches to the debugger, as it has no statements, does not keep qdbg waiting
    emptyProgramTest() {
        hash<auto> res = runQdbg("%modern\n", ("quit",));
        assertEq(0, res.rc);
        assertFalse(res.out =~ /there is no current program/, "no command is processed before the program attaches");
    }
}
%else
#! the cases need the process module, which runs the debugger tools (see DebugToolRunner)
public class QdbgScriptBase inherits QUnit::Test {
    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        addTestCase("the cases of part " + part, sub () {
            testSkip("no process module 2.2 or later");
        });
        set_return_value(main());
    }
}
%endif
