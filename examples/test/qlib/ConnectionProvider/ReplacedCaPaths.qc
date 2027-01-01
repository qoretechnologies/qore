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
                if (l[0] == "governed" || l[0] == "sandbox") {
                    # code that a sandbox governs gets no environment variables for a connection of its own
                    checkRefused(error, dir, label);
                    continue;
                }
                if (l[2] == "redirect, missing file") {
                    # the client needs the certificates only when it is redirected to a server with TLS
                    assertRegex("No such file", error, label);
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
                if ((l[0] == "sandbox" || l[0] == "restricted") && (l[2] == "file" || l[2] == "directory")
                    && l[3] != "copy") {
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
                checkLent(l[0], l[1], l[2], l[3], error, written, label);
            }
            assertEq(LentCounts{calls}, count, mode + ": result count");
        }
    }

    #! compares the result of a client of a lent connection with the result of the same paths written out
    /** The connection reads the certificates when it creates a client, as only it has the permission for the
        reference; a client with written paths reads them when it needs them.  So an error in reading them can come
        earlier, with the code of the file; a certificate that cannot be read is never ignored where it is needed.
    */
    private checkLent(string caller, string connection, string location, string method, string error, string written,
            string label) {
        string code = error.split(":")[0] ?? "";
        string written_code = written.split(":")[0] ?? "";
        if (method == "copy" && code == "ENV-SUBSTITUTION-ERROR") {
            # a copy that the code makes of the connection has no permission of the host
            assertNRegex("No such file", error, label);
            return;
        }
        if (code == written_code) {
            assertEq(written_code, code, label);
            return;
        }
        label = sprintf("%s: %s; written out: %s", label, error, written);
        # the error in reading the certificates, if they cannot be read
        *string unread;
        if (caller =~ /^sandbox without files/) {
            unread = "FILESYSTEM-ACCESS-DENIED";
        } else if (location =~ /^missing file/) {
            unread = "FILE-OPEN2-ERROR";
        } else if (location =~ /^missing/) {
            unread = "SSLTRUSTSTORE-ERROR";
        }
        if (!unread) {
            # code without access to files gets the client of a connection that has read the certificates itself; the
            # client with written paths asks the code for access to them
            assertRegex("^sandbox, no files or network\\|(rest|rests|rests, signer)\\|(async|ping)$",
                sprintf("%s|%s|%s", caller, connection, method), label);
            assertEq("ILLEGAL-FILESYSTEM-ACCESS", written_code, label);
            assertEq("", code, label);
            return;
        }
        if (code == unread) {
            return;
        }
        if (connection =~ /^(unstructuredhttp|http, TLS proxy)/) {
            # the connection has no TLS, but its platform client or proxy has: without the certificates, the client
            # refuses that server, also if a trust store is given; a leased connection has not used the proxy yet
            if (code == "" && method == "async") {
                assertEq("http, TLS proxy, not verified", connection, label);
                return;
            }
            assertRegex("^SOCKET-SSL-ERROR: .*certificate verify failed", error, label);
            return;
        }
        # a REST client without TLS needs no certificates; it refuses every server with TLS
        assertEq("", code, label);
        assertTrue(inlist(connection, ("rest", "chroma")), label);
    }

    #! checks that a connection is refused whose locations the calling code wrote with a variable
    private checkRefused(string error, string dir, string label) {
        assertRegex("^ENV-SUBSTITUTION-ERROR: ", error, label);
        assertEq(-1, error.find(dir), label + ": path");
    }

    #! checks that locations given with a variable verify the server as the same locations written out do
    private checkSame(string caller, string name, string error, string written, string dir, string label) {
        if (caller == "governed" || caller == "sandbox") {
            checkRefused(error, dir, label);
            # what a client accepts that reads the written locations with the policy of a sandbox
            assertEq(inlist(name, Accepted), written == "", sprintf("%s: written out: %s", label, written));
            return;
        }
        assertEq(written == "", error == "", sprintf("%s: %s, written out: %s", label, error, written));
        assertEq(written.split(":")[0], error.split(":")[0], label + ": error code");
        if (caller != "host") {
            assertEq(-1, error.find(dir), label + ": path");
        }
    }
}
