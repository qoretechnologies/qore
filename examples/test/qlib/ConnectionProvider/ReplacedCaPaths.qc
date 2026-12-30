# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright 2026 Qore Technologies, s.r.o.
#
# The cases of the ReplacedCaPaths-<n>.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase())

#! CA certificates whose paths were given with variables verify a server for the host and for governed code alike
/** The environment variables are replaced with the values of the environment that the process started with, so the
    requests are in programs in replaced-ca-paths.  Each program is run in ast and ir mode and in one of the two native
    modes: with the settings of ExecModeHarness both compile a function when it is called first, and most of the time
    of a native run is spent on the compilation of the modules.
*/
public class ReplacedCaPathsBase inherits QUnit::Test {
    public {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! The number of results of lent-ca-paths.q for each argument
        /** All connections: 124 methods of 20 connections with 4 sets of locations, for 6 callers with a sandbox and 3
            without one, and 98 of them with 8 other sets of locations, for 2 and 3 callers.  Selected: 74 methods of 12
            connections with 3 sets of locations, for 6 callers, and 14 of 3 connections with 5 other sets, for 5.
        */
        const LentCounts = {
            "governed": 6 * 4 * 124 + 2 * 8 * 98,
            "other": 3 * 4 * 124 + 3 * 8 * 98,
            "selected": 6 * 3 * 74 + 5 * 5 * 14,
        };

        #! The locations that verify the server for code that a sandbox governs
        const Accepted = (
            "directory, good",
            "directory, empty file",
            "directory, comment before",
            "directory, damaged last",
            "directory, second in the file",
            "directory, name of another certificate",
            "directory, second number",
            "other file and directory, good",
            "other file and directory, empty file",
            "file and directory, good",
            "file and directory, empty file",
            "file and directory, empty",
            "file and directory, commented out",
            "file, second in the file",
        );
    }

    #! adds the cases of the given part
    /** @param name the name of the test
        @param part the part of the cases to run
    */
    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        # the jit mode has a part of its own, as most of its time is spent on compilation
        addPartCase(1, "ast, ir: requests", \testExecModes(), (("ast", "ir"),));
        # every client in ir mode, and each kind of caller, connection and location in the other modes
        addPartCase(2, "ir: clients that code in a sandbox creates with a connection that it was lent", \testLent(),
            ("governed", ("ir",)));
        addPartCase(3, "ir: clients that other code creates with a connection that it was lent", \testLent(),
            ("other", ("ir",)));
        addPartCase(4, "ast: selected clients of a connection that was lent", \testLent(), ("selected", ("ast",)));
        addPartCase(5, "tiered: selected clients of a connection that was lent", \testLent(),
            ("selected", ("tiered",)));
        addPartCase(6, "jit: requests", \testExecModes(), (("jit",),));
        # runs the cases after they are all added
        set_return_value(main());
    }

    #! adds the test case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! sends requests to servers whose issuer is found with paths that have a variable
    /** @param modes the execution modes
    */
    testExecModes(list<string> modes) {
        if (*string reason = ServiceTlsPki::unavailable()) {
            testSkip(reason);
        }
        TmpDir tmp();
        foreach string mode in (modes) {
            string dir = tmp.path + "/" + mode;
            string out = runProgram("replaced-ca-paths.q", mode, dir);
            int count = 0;
            int same = 0;
            foreach string line in (out.split("\n")) {
                if (!line.val()) {
                    continue;
                }
                list<string> l = line.split("|");
                string label = sprintf("%s: %s, files %s: %s", mode, l[0], l[1], l[2]);
                string error = l[3] ?? "";
                if (l[1] == "same") {
                    ++same;
                    checkSame(l[0], l[2], error, l[4] ?? "", dir, label);
                    continue;
                }
                ++count;
                if (l[2] =~ /^redirect/) {
                    checkRedirect(l[0], l[1], l[2], error, label);
                } else if (l[1] == "refused") {
                    # the file is refused before a connection is made, with the path as it was written
                    assertRegex("^FILESYSTEM-ACCESS-DENIED: the path of the \"ssl_ca_(file|path)\" option: "
                        "\"\\$TEST_CA_DIR/((pki|other)/(ca\\.pem|cadir)|removed\\.pem)\": access is not "
                        "permitted", error, label);
                } else if (l[2] =~ /^(other issuer|server of another issuer)/) {
                    assertRegex("certificate", error, label);
                    assertNRegex("ssl_ca_", error, label);
                } else if (l[0] == "host" && l[2] =~ /^WebSocket/) {
                    # the host's client reads the file again, which does not exist any more
                    assertRegex("No such file", error, label);
                    assertNRegex("SSLTRUSTSTORE-ERROR|ssl_ca_", error, label);
                } else {
                    assertEq("", error, label);
                }
                if (l[0] != "host") {
                    assertEq(-1, error.find(dir), label + ": path");
                }
            }
            # 15 requests, each once by the host and in two ways by governed code with two policies
            assertEq(15 * 5, count, mode + ": result count");
            # 33 locations, for five kinds of calling code
            assertEq(33 * 5, same, mode + ": location count");
        }
    }

    #! runs a program with a new directory for its certificates and returns its output
    private string runProgram(string program, string mode, string dir, string arg = "") {
        string qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        mkdir_ex(dir, 0700);
        return ExecModeHarness::run(sprintf("env TEST_CA_DIR='%s' LD_LIBRARY_PATH='%s' DYLD_LIBRARY_PATH='%s' '%s' "
            "-b --enable-debug --exec-mode=%s '%s/replaced-ca-paths/%s' %s", dir, libqore_dir, libqore_dir, qore_bin,
            mode, get_script_dir(), program, arg), ExecModeHarness::NativeCheck::None);
    }

    #! compares the clients of a connection whose paths have a variable with those of the same paths written out
    /** @param calls the calls that lent-ca-paths.q makes
        @param modes the execution modes
    */
    testLent(string calls, list<string> modes) {
        if (*string reason = ServiceTlsPki::unavailable()) {
            testSkip(reason);
        }
        TmpDir tmp();
        foreach string mode in (modes) {
            string dir = tmp.path + "/" + mode;
            int count = 0;
            foreach string line in (runProgram("lent-ca-paths.q", mode, dir, calls).split("\n")) {
                if (!line.val()) {
                    continue;
                }
                list<string> l = line.split("|");
                string label = sprintf("%s: %s, %s, %s: %s", mode, l[0], l[1], l[2], l[3]);
                string error = l[4] ?? "";
                string written = l[5] ?? "";
                ++count;
                # the code gets the client's result, or the same kind of error, and no replaced value
                assertEq(-1, error.find(dir), label + ": path");
                assertNRegex("METHOD-DOES-NOT-EXIST|RUNTIME-TYPE-ERROR", error, label);
                if ((l[0] == "sandbox" || l[0] == "restricted") && (l[2] == "file" || l[2] == "directory")) {
                    # the call succeeds with certificates that can be read; the server sends no events
                    if (l[1] =~ /^sse/ && l[3] != "handler") {
                        assertRegex("^SSE-(CONNECT-)?ERROR: .*application/json", error, label);
                    } else {
                        assertEq("", error, label);
                    }
                }
                if (l[0] =~ /no .*network$/ && error =~ /^INVALID-FUNCTION-ACCESS/) {
                    # the code got the client, but may not call its method
                    assertRegex("restricted by PO_NO_NETWORK", error, label);
                    continue;
                }
                if (l[2] =~ /^(file URL|missing file URL|file and data|missing file and data)/) {
                    # the locations are read when the client is created, also for a client without TLS
                    assertEq(written.split(":")[0], error.split(":")[0], label);
                    continue;
                }
                if (l[1] =~ /not verified/ && written =~ /^(SSLTRUSTSTORE-ERROR|FILESYSTEM-ACCESS-DENIED)/) {
                    # the client refuses the TLS server also if the server is not verified otherwise; a leased
                    # connection has not used the proxy yet
                    assertEq(l[3] == "async", error == "", sprintf("%s: %s; written out: %s", label, error, written));
                    continue;
                }
                if (l[3] == "handler" && written == "" && l[2] =~ /^missing|^file|^directory/
                    && error =~ /^(SSLTRUSTSTORE-ERROR|FILESYSTEM-ACCESS-DENIED)/) {
                    # certificates that cannot be read are found when the handler is created, not when it is used
                    assertTrue(l[1] == "rests" && (l[2] =~ /^missing/ || l[0] =~ /without files/), label);
                    continue;
                }
                if (l[1] =~ /^unstructuredhttp(, pinned)?$/ && l[3] !~ /own pin/
                    && written =~ /^(SSLTRUSTSTORE-ERROR|FILESYSTEM-ACCESS-DENIED)/) {
                    # the connection has no TLS, but its platform client has; a certificate that the code pins itself
                    # does not replace the certificates that cannot be read, which are an error then
                    # without the certificates, the client refuses the server, also if a trust store is given
                    assertRegex("^SOCKET-SSL-ERROR: .*certificate verify failed", error, label);
                    continue;
                }
                if (l[1] == "rests, signer" && l[3] == "async" && written =~ /^ILLEGAL-FILESYSTEM-ACCESS/) {
                    # the client of the token requests asks the code for access to files that are written out; the
                    # connection has read those with a variable, as it does without a token signer
                    assertEq(l[0] =~ /without files/ ? "FILESYSTEM-ACCESS-DENIED"
                        : l[2] =~ /^missing/ ? "SSLTRUSTSTORE-ERROR" : "", error.split(":")[0] ?? "",
                        sprintf("%s: %s; written out: %s", label, error, written));
                    continue;
                }
                if (l[0] =~ /^sandbox.*, no .*network$/ && written =~ /^PERMISSION-DENIED/) {
                    # the call is refused; certificates that cannot be read are found before that
                    assertRegex("^(PERMISSION-DENIED|SSLTRUSTSTORE-ERROR|FILESYSTEM-ACCESS-DENIED): ", error, label);
                    continue;
                }
                assertEq(written.split(":")[0], error.split(":")[0],
                    sprintf("%s: %s; written out: %s", label, error, written));
            }
            assertEq(LentCounts{calls}, count, mode + ": result count");
        }
    }

    #! checks a request to a server without TLS that redirects it to the TLS server
    /** The client needs the certificates only when it is redirected: without them, it refuses the TLS server
    */
    private checkRedirect(string caller, string files, string name, string error, string label) {
        if (name == "redirect, missing file") {
            assertNeq("", error, label);
            if (caller == "host") {
                return;
            }
        } else if (files != "refused") {
            assertEq("", error, label);
            return;
        }
        # a client that has no certificates verifies no server
        assertRegex("certificate", error, label);
        assertNRegex("ssl_ca_|/pki/", error, label);
    }

    #! checks that locations given with a variable verify the server as the same locations written out do
    private checkSame(string caller, string name, string error, string written, string dir, string label) {
        assertEq(written == "", error == "", sprintf("%s: %s, written out: %s", label, error, written));
        assertEq(written.split(":")[0], error.split(":")[0], label + ": error code");
        if (caller != "host") {
            assertEq(-1, error.find(dir), label + ": path");
        }
        # the clients of the other callers read the locations without a policy of a sandbox, as before
        if (caller == "governed" || caller == "sandbox") {
            # what a client accepts that reads the locations with the policy of a sandbox
            assertEq(inlist(name, Accepted), error == "", sprintf("%s: %s", label, error));
        }
    }
}
