# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the cases of the StdioStdDescriptorRefill-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! A standard descriptor that is closed when a sandbox is activated is reopened on the null device (qore#8347)
/** When a sandbox manager is given to a Program (Program::setSandboxManager(), QoreProgram::setSandboxManager()), each
    of the standard descriptors 0, 1 and 2 that the process has closed is reopened on the null device, so that no
    descriptor that the sandboxed code creates afterwards (a socket, a pipe, a file) takes the number of a standard
    descriptor.  The reopened descriptors are inherited by the programs that the process starts, as standard
    descriptors are.  If a descriptor cannot be reopened, Program::setSandboxManager() and the variant of
    QoreProgram::setSandboxManager() with an ExceptionSink refuse the activation (the Program gets no manager); the
    variant without one throws nothing and sets the manager together with one that denies every policy access.  The
    reopening handles another thread that changes the descriptor table between the check of a descriptor and the open
    (it never replaces a descriptor that may be another thread's), interrupted calls, and a descriptor that cannot be
    made inheritable.

    The cases run in child processes whose standard descriptors are /dev/null and whose native code closes descriptor
    0, 1 or 2, or all three, before the activation, in each execution mode.  The C++ API, the failures and the
    concurrent changes are made deterministic with debug hooks, which only debug builds have.

    Another thread of the process can hold a descriptor on a closed standard number when a sandbox is activated, which
    the reopening leaves to it; once the thread closes it, the number is free with the sandbox active, and still no
    socket that the library creates, nor a pipe or a file of restricted code, takes it (qore#8533): the first one that
    is created on it is moved, and the null device is put on the number again (qore#8540).  The children have
    such threads of their own (the async I/O threads that run the socket operations, for example), so what a closed
    standard descriptor refers to after the activation is checked only when the record of the reopening (debug builds)
    shows that it was reopened.

    The cases run about 210 children one after the other, in three parts (see addPartCase()),
    StdioStdDescriptorRefill-<n>.qtest, of about the same number of children.  Children at the same time would not
    help where the time is needed: with one CPU they take longer than one after the other.
*/
class StdioStdDescriptorRefillBase inherits QUnit::Test {
    public {
        #! the execution modes of the child processes
        const Modes = ("ast", "ir", "jit", "tiered");

        #! the standard descriptors closed by a child
        const Closed = ("0", "1", "2", "all");

        #! the contexts in which a sandbox manager is given to the Program
        const Activated = ("restricting", "isolation", "trusted");

        #! the APIs that the code of the Program opens descriptors with
        const Apis = ("socket", "pipe", "file");

        #! the APIs that the code of the Program (or the host: "host-socket") creates a descriptor with in the transient
        #! context
        const TransientApis = ("socket", "udp-socket", "unix-socket", "connect", "accept", "poll-accept",
            "poll-accept-late", "pipe", "file", "host-socket");
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "a sandbox activated with standard descriptors closed", \activatedTest());
        addPartCase(1, "the activation is refused if a descriptor cannot be reopened", \failureTest());
        addPartCase(2, "a descriptor held on a closed standard number across the activation", \transientTest());
        addPartCase(2, "the C++ API", \cppApiTest());
        addPartCase(3, "no sandbox activated", \noSandboxTest());
        addPartCase(3, "no sandbox activated, another thread holding the lowest closed standard descriptor",
            \noSandboxHeldTest());
        addPartCase(3, "concurrent changes of the descriptor table and faults", \branchTest());
        addPartCase(3, "a refused replacement of a manager changes no descriptor", \unauthorizedTest());
        addPartCase(3, "the records of a reopening that another thread's descriptor met", \foundClosedTest());
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! returns the descriptors that \a closed names
    private static list<int> closedFds(string closed) {
        return closed == "all" ? (0, 1, 2) : (closed.toInt(),);
    }

    #! runs the child with the given descriptors closed, in the given mode and ctx, and returns its results
    private hash<string, string> runChild(string closed, string mode, string ctx, *string api) {
        # a short directory: the child binds a UNIX socket in it, whose path must fit in sockaddr_un.sun_path (104
        # bytes on macOS, where TMPDIR is long)
        TestSocketDir dir();
        string out = dir.path + "/result.txt";
        # the standard descriptors are /dev/null (the child closes some of them): no case can reach a terminal
        string cmd = sprintf("'%s' -b --exec-mode=%s '%s/stdio-std-descriptor-refill-child.q' '%s' %s %s %s "
            "</dev/null >/dev/null 2>&1", TestInterpreter::qore_interpreter(), mode, get_script_dir(), out, ctx,
            closed, api ?? "");
        string label = sprintf("closed %s %s/%s", closed, ctx, mode) + (api ? " " + api : "");
        assertEq(0, system(cmd), label + ": the child ended");
        hash<string, string> rv;
        if (is_file(out)) {
            foreach string line in (ReadOnlyFile::readTextFile(out).split("\n")) {
                if (line) {
                    *list<auto> w = regex_extract(line, "^([^ ]+ [^ ]+) (.*)$");
                    assertTrue(exists w, sprintf("%s: the child reported a result line: %y", label, line));
                    if (w) {
                        rv{w[0]} = w[1];
                    }
                }
            }
        }
        assertGt(0, rv.size(), label + ": the child reported");
        assertFalse(rv.hasKey("error -"), sprintf("%s: the child had no error: %y", label, rv."error -"));
        return rv;
    }

    #! asserts that each descriptor in \a value (space-separated) is above the standard descriptors
    private assertNotStandard(string label, *string value) {
        assertTrue(value =~ /^[0-9]+( [0-9]+)*$/, sprintf("%s: descriptors were opened: %y", label, value));
        if (!value) {
            return;
        }
        foreach string fd in (value.split(" ")) {
            assertGt(2, fd.toInt(), sprintf("%s: descriptor %s is not a standard descriptor", label, fd));
        }
    }

    #! returns True if the reopening reopened descriptor \a fd, which a test closed, according to the record of the
    #! reopening with \a prefix in \a r, or if there is no record (no debug build)
    /** Another thread of the process (an async I/O thread, a library's background thread) can hold a descriptor on a
        closed standard number when the descriptors are reopened, which the reopening then leaves to it (qore#8533):
        what the number refers to afterwards depends on that thread, so it is checked only for a reopened descriptor.
        A descriptor that is not reopened must have been found open on another thread's file; found open on the null
        device, it is a descriptor of the process's own, which is a failure unless \a own_null is set (the case left
        the descriptor open on the null device that it was opened on)
    */
    private bool reopened(hash<string, string> r, string prefix, int fd, string label, bool own_null = False) {
        *string state = r{prefix + " " + fd};
        if (!exists state || state == "reopened") {
            return True;
        }
        if (own_null && state == "open-null") {
            return False;
        }
        assertForeign(state, sprintf("%s: descriptor %d was reopened, or found open on another thread's file", label,
            fd));
        return False;
    }

    #! returns True if a descriptor that the reopening found open was another thread's, according to its record state
    /** \c "open-other": open on a file that is not the null device; \c "gone": found open by its check, and closed by
        the thread that held it before the record could identify its file (qore#8593)
    */
    private static bool foreign(*string state) {
        return state == "open-other" || state == "gone";
    }

    #! asserts that a descriptor that the reopening found open was another thread's (see foreign())
    private assertForeign(*string state, string label) {
        assertTrue(foreign(state), sprintf("%s: %y", label, state));
    }

    #! asserts that the closed descriptors were reopened on the null device and are inherited
    /** A descriptor that another thread held when the descriptors were reopened (see reopened()) is left to the
        thread, and when it closes it, a File of code that the standard-stream rule allows (the host's, or that of a
        Program with a trusted manager) can take the number; sockets never can once a sandbox is active, nor can the
        Files of restricted code (qore#8533)

        @param own_null_fds the closed descriptors that the process's own null device was put on before (a descriptor
        of the library was moved off them once a sandbox was active, and the null device put on them: qore#8540);
        they may be found open on it, and must then still be open on the null device and be inherited
    */
    private assertRefilled(hash<string, string> r, string label, string closed, bool restricted = True,
            list<int> own_null_fds = ()) {
        bool all_reopened = True;
        foreach int fd in (closedFds(closed)) {
            bool own_null = own_null_fds.contains(fd);
            if (!reopened(r, "refill", fd, label, own_null)) {
                if (own_null && r{"refill " + fd} == "open-null") {
                    assertEq("True", r{"inherited " + fd}, sprintf("%s: descriptor %d is open on the null device "
                        "that the move put on it, and not close-on-exec", label, fd));
                    assertEq("null", r{"is " + fd}, sprintf("%s: descriptor %d is still open on the null device",
                        label, fd));
                    continue;
                }
                all_reopened = False;
                continue;
            }
            assertEq("True", r{"inherited " + fd}, sprintf("%s: descriptor %d is open and not close-on-exec", label,
                fd));
            assertEq("null", r{"is " + fd}, sprintf("%s: descriptor %d is open on the null device", label, fd));
        }
        foreach string api in (Apis) {
            if (api == "socket" || restricted || all_reopened) {
                assertNotStandard(sprintf("%s: %s", label, api), r{"pgm " + api});
            }
        }
        if (all_reopened) {
            assertNotStandard(label + ": the host's next file", r."host file");
        }
    }

    activatedTest() {
        foreach string closed in (Closed) {
            foreach string ctx in (Activated) {
                foreach string mode in (Modes) {
                    string label = sprintf("closed %s %s/%s", closed, ctx, mode);
                    assertRefilled(runChild(closed, mode, ctx), label, closed, ctx != "trusted");
                }
            }
        }
    }

    #! both variants of QoreProgram::setSandboxManager() in the C++ API reopen the closed descriptors
    cppApiTest() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("the check needs a debug build");
        }
        foreach string closed in (Closed) {
            foreach string ctx in (("cpp", "cpp-xsink")) {
                foreach string mode in (Modes) {
                    string label = sprintf("closed %s %s/%s", closed, ctx, mode);
                    assertRefilled(runChild(closed, mode, ctx), label, closed);
                }
            }
        }
    }

    #! without a sandbox, a closed standard descriptor is left closed: the next descriptor takes its number, as before
    noSandboxTest() {
        foreach string closed in (Closed) {
            list<int> fds = closedFds(closed);
            # the runs in which the socket took the lowest closed number
            int took;
            foreach string mode in (Modes) {
                string label = sprintf("closed %s none/%s", closed, mode);
                hash<string, string> r = runChild(closed, mode, "none");
                int fd = r."pgm socket".toInt();
                if (fd == fds[0]) {
                    assertEq("socket", r."pgm socket-lowest", label + ": the socket holds the lowest closed number");
                    ++took;
                    continue;
                }
                # a descriptor that another thread of the process opens can hold the number for a moment when
                # the socket is created, which then gets another number (qore#8593): the number is then free again
                # when the child examines it, or open on neither the null device nor anything else of the child's
                # own; a number held by the null device would be a descriptor of the process's own
                assertTrue(r."pgm socket-lowest" == "free" || r."pgm socket-lowest" == "other", sprintf("%s: the "
                    "socket got %d, and the lowest closed number was held by another thread: %y", label, fd,
                    r."pgm socket-lowest"));
            }
            assertGt(0, took, sprintf("closed %s none: the socket took the lowest closed standard descriptor in some "
                "run", closed));
        }
    }

    #! without a sandbox, a descriptor that another thread holds on the lowest closed standard number when the socket of
    #! the code is created leaves the socket the next free number; noSandboxTest() accepts it as such (qore#8593)
    /** The thread's file on the lowest number is deterministic; the number that the socket takes next is not: a
        descriptor that another thread of the child opens for a moment can hold the next closed standard number too,
        so the socket then takes a higher one.  What holds the next closed number then is examined: it is free again or
        another descriptor, never the null device (no descriptor is moved without a sandbox); the runs in which the
        socket took it are counted.
    */
    noSandboxHeldTest() {
        foreach string closed in (Closed) {
            list<int> fds = closedFds(closed);
            # the runs in which the socket took the next closed standard number
            int took_next = 0;
            foreach string mode in (Modes) {
                string label = sprintf("closed %s none-held/%s", closed, mode);
                hash<string, string> r = runChild(closed, mode, "none-held");
                assertEq(fds[0].toString(), r."held fd", label + ": the other thread holds the lowest closed number");
                assertEq("closed", r."held close", label + ": the other thread closed its descriptor afterwards");
                # what noSandboxTest() checks when the socket did not take the lowest closed number
                assertEq("other", r."pgm socket-lowest", label + ": the lowest closed number is held by the other "
                    "thread's file");
                if (fds.size() == 1) {
                    assertGt(2, r."pgm socket".toInt(), label + ": the socket takes a number above 2");
                    assertFalse(exists r."pgm socket-next", label + ": no next closed number is examined");
                    continue;
                }
                assertTrue(fds[0].toString() != r."pgm socket", label + ": the socket does not take the held number");
                if (r."pgm socket-next" == "socket") {
                    assertEq(fds[1].toString(), r."pgm socket", label + ": the socket takes the next closed standard "
                        "descriptor");
                    ++took_next;
                } else {
                    # a descriptor that another thread opened for a moment took it: the socket took a higher number
                    assertTrue(inlist(r."pgm socket-next", ("free", "other")), sprintf("%s: the next closed number "
                        "is held by another descriptor of the process, not the null device: %y", label,
                        r."pgm socket-next"));
                    assertGt(fds[1], r."pgm socket".toInt(), label + ": the socket takes a higher number");
                }
            }
            if (fds.size() > 1) {
                # nothing else holds the number in nearly every run (each moment is short)
                assertGt(0, took_next, sprintf("closed %s none-held: the socket took the next closed standard "
                    "descriptor in some run (%d of %d)", closed, took_next, Modes.size()));
            }
        }
    }

    failureTest() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("the check needs a debug build");
        }
        foreach string closed in (Closed) {
            # the runs in which the reopening of each variant failed
            hash<string, int> failed = {"refill-qore": 0, "refill-xsink": 0, "refill-void": 0};
            foreach string mode in (Modes) {
                string label = sprintf("closed %s failure/%s", closed, mode);
                hash<string, string> r = runChild(closed, mode, "failure");
                if (foundClosed(r, "refill-qore", closed, label)) {
                    ++failed."refill-qore";
                    assertEq("SANDBOX-STANDARD-DESCRIPTOR-ERROR", r."activation qore", label
                        + ": Program::setSandboxManager() is refused");
                    assertEq("none", r."activation manager", label + ": the Program has no manager");
                }
                if (foundClosed(r, "refill-xsink", closed, label)) {
                    ++failed."refill-xsink";
                    assertEq("SANDBOX-STANDARD-DESCRIPTOR-ERROR", r."activation cpp-xsink", label
                        + ": QoreProgram::setSandboxManager() with an ExceptionSink is refused");
                    assertEq("none", r."activation cpp-xsink-manager", label + ": the Program of the C++ API has no "
                        "manager");
                }
                # the variant without an ExceptionSink throws nothing
                assertEq("done", r."activation cpp-void", label + ": QoreProgram::setSandboxManager() throws "
                    "nothing");
                assertEq("set", r."activation cpp-void-manager", label + ": the Program of the C++ API has the "
                    "manager");
                if (foundClosed(r, "refill-void", closed, label)) {
                    ++failed."refill-void";
                    # it fails closed: the code is also governed by the manager that denies every policy access
                    foreach string api in (("socket", "file")) {
                        assertNeq("opened", r{"activation cpp-void-" + api}, sprintf("%s: the code of the Program "
                            "of the C++ API cannot open a %s", label, api));
                        assertTrue(exists r{"activation cpp-void-" + api}, sprintf("%s: the %s case ran", label,
                            api));
                    }
                    # the failed reopening reopened no descriptor: the first closed one that it found is left closed
                    assertEq((), (select closedFds(closed), r{"refill-void " + $1} == "reopened"), label
                        + ": the failed reopening reopened no descriptor");
                    assertTrue((select closedFds(closed), r{"refill-void " + $1} == "closed").size() == 1, label
                        + ": the failed reopening left a closed descriptor closed");
                }
                # the activation without the failure reopens them; once the variant without an ExceptionSink set its
                # manager, a descriptor that the library created on a closed number (the socket of its case, or a
                # file that it reads for itself) was moved off it, and the null device put on it (qore#8540), which
                # is opened at the lowest free number and stays there too if that is another closed standard number
                # (q_std_heal()): the reopening then finds those numbers open on the null device, which no number can
                # be without a move
                list<int> moves = map $1.toInt(), r."failure moves".split(" ");
                assertEq(3, moves.size(), label + ": the moves off the standard numbers are recorded");
                assertRefilled(r, label, closed, True, (foldl $1 + $2, moves) > 0 ? closedFds(closed) : ());
            }
            # each variant failed in some run, so that each case was observed
            foreach hash<auto> i in (failed.pairIterator()) {
                assertGt(0, i.value, sprintf("closed %s failure: the reopening of %s failed in some run", closed,
                    i.key));
            }
        }
    }

    #! foundClosed() tells a failed reopening from one that found every closed number held by another thread
    foundClosedTest() {
        # the first closed descriptor found closed: the reopening failed there
        assertTrue(foundClosed({"r 0": "closed", "r 1": "unchecked", "r 2": "unchecked"}, "r", "all", "all"));
        # another thread held descriptor 0, and descriptor 1 was found closed
        assertTrue(foundClosed({"r 0": "open-other", "r 1": "closed", "r 2": "unchecked"}, "r", "all", "held 0"));
        assertTrue(foundClosed({"r 0": "open-null", "r 1": "open-null", "r 2": "closed"}, "r", "2", "2"));
        # another thread held each closed number when it was checked: nothing failed
        assertFalse(foundClosed({"r 0": "open-null", "r 1": "open-null", "r 2": "open-other"}, "r", "2", "held 2"));
        assertFalse(foundClosed({"r 0": "open-other", "r 1": "open-other", "r 2": "open-other"}, "r", "all",
            "held all"));
        # another thread's descriptor that was found open and closed before it could be identified (qore#8593)
        assertFalse(foundClosed({"r 0": "gone", "r 1": "open-other", "r 2": "gone"}, "r", "all", "gone"));
        assertFalse(reopened({"record 1": "gone"}, "record", 1, "gone"));
        assertFalse(reopened({"record 1": "gone"}, "record", 1, "gone, own null", True));
        assertFalse(raceRan({"branch race-opened": "-1", "branch unused": "0 0 2", "record 2": "gone"}, 2,
            "held at check, gone"));
        # the simulated thread took the descriptor as planned
        assertTrue(raceRan({"branch race-opened": "0", "branch unused": "0 0 -1"}, 0, "race"));
        assertTrue(raceRan({"branch race-opened": "2", "branch unused": "0 0 -1"}, 2, "restart"));
        # another thread held the descriptor between the check and the simulated open
        # (the reopening then reopened it once that thread closed it, or found it open on that thread's file)
        assertFalse(raceRan({"branch race-opened": "36", "branch unused": "0 0 -1", "record 0": "reopened",
            "is 0": "null"}, 0, "held after check, reopened"));
        assertFalse(raceRan({"branch race-opened": "36", "branch unused": "0 0 -1", "record 0": "open-other",
            "is 0": "other"}, 0, "held after check, left"));
        # another thread held the descriptor when it was checked: the simulated thread was not started
        assertFalse(raceRan({"branch race-opened": "-1", "branch unused": "0 0 2", "record 2": "open-other"}, 2,
            "held at check"));
    }

    #! returns True if the reopening with the failure, whose record has \a prefix in \a r, found one of the
    #! descriptors that the child closed still closed, so that it failed
    /** Descriptors that another thread of the process opens can hold each of the closed numbers
        for a moment when they are checked: the reopening then finds them open, reopens nothing, and succeeds
        (qore#8593); each of them must have been found open on another thread's file then
    */
    private bool foundClosed(hash<string, string> r, string prefix, string closed, string label) {
        list<int> fds = closedFds(closed);
        if ((select fds, r{prefix + " " + $1} == "closed").size()) {
            return True;
        }
        foreach int fd in (fds) {
            assertForeign(r{prefix + " " + fd}, sprintf("%s: %s: descriptor %d was found closed, or open on another "
                "thread's file", label, prefix, fd));
        }
        return False;
    }

    #! the branches of the reopening for concurrent changes of the descriptor table and for faults, made
    #! deterministic with a debug plan
    branchTest() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("the check needs a debug build");
        }
        # the runs in which the thread that the plan simulates took the descriptor of its case
        int race_ran;
        int restart_ran;
        int gone_ran;
        # the runs in which other threads took the descriptors that the simulated thread closed, as the plan intends
        int restart_taken_ran;
        int gone_taken_ran;
        # the runs in which the interruptions and the fault of close-on-exec were met
        int eintr_ran;
        int setfd_ran;
        foreach string mode in (Modes) {
            # another thread takes descriptor 0 between its check and the open: its descriptor is kept, and the one
            # opened for the reopening is closed
            {
                string label = sprintf("branch race/%s", mode);
                hash<string, string> r = runChild("0", mode, "branch-race");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                if (raceRan(r, 0, label)) {
                    ++race_ran;
                    assertEq("race", r."is 0", label + ": descriptor 0 is still the other thread's");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
                assertEq("null", r."is 1", label + ": descriptor 1 is unchanged");
                assertEq("null", r."is 2", label + ": descriptor 2 is unchanged");
            }
            # another thread takes descriptor 2 and closes descriptors 0 and 1 meanwhile: the open takes descriptor
            # 0, and the descriptors are checked again, which reopens descriptor 1
            {
                string label = sprintf("branch restart/%s", mode);
                hash<string, string> r = runChild("2", mode, "branch-restart");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                bool ran = raceRan(r, 2, label);
                if (ran) {
                    ++restart_ran;
                }
                # another thread of the process can open a descriptor on 0 or 1 while they are closed (qore#8533);
                # when the simulated thread was not started (another thread held descriptor 2 at its check), it closed
                # neither of them, and they are still open on the null device that the child was started with; when it
                # was started, it closed them whatever number its open got
                bool own_null = r."branch race-opened".toInt() == -1;
                # when other threads took both of them after the simulated thread's closes, the open got a number
                # above 2 and the descriptors were not checked again: their records are those of their first check,
                # on the child's own null device (see branch restart-taken)
                bool not_checked_again = ran && r."record 0" == "open-null" && r."record 1" == "open-null";
                if (not_checked_again) {
                    assertEq("open-other", r."record 2", label + ": descriptor 2 is the simulated thread's");
                }
                foreach int fd in ((0, 1)) {
                    if (!not_checked_again && reopened(r, "record", fd, label, own_null)) {
                        assertEq("null", r{"is " + fd}, sprintf("%s: descriptor %d is reopened", label, fd));
                        assertEq("True", r{"inherited " + fd}, sprintf("%s: descriptor %d is inherited", label, fd));
                    }
                }
                if (ran) {
                    assertEq("race", r."is 2", label + ": descriptor 2 is still the other thread's");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
            }
            # as restart, and other threads then take descriptors 0 and 1 (simulated): the open gets a number above
            # 2, which is closed, and the descriptors are not checked again, so the records of 0 and 1 are those of
            # their first check, on the child's own null device
            {
                string label = sprintf("branch restart-taken/%s", mode);
                hash<string, string> r = runChild("2", mode, "branch-restart-taken");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                # other threads of the process can take the numbers too (qore#8533), and the simulated ones then get
                # others
                if (raceRan(r, 2, label) && r."branch race-retaken" == "3") {
                    ++restart_taken_ran;
                    foreach int fd in ((0, 1)) {
                        assertEq("open-null", r{"record " + fd}, sprintf("%s: descriptor %d was checked once", label,
                            fd));
                        assertEq("race", r{"is " + fd}, sprintf("%s: descriptor %d is the other thread's", label,
                            fd));
                    }
                    assertEq("open-other", r."record 2", label + ": descriptor 2 is the simulated thread's");
                    assertEq("race", r."is 2", label + ": descriptor 2 is still the other thread's");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
            }
            # as restart, with descriptor 0 closed by the simulated thread: on the second check, descriptor 1 is found
            # open and cannot be identified, as when another thread's descriptor on it is closed between the check and
            # the fstat(): it is recorded as gone, never with the file of the first check (qore#8593)
            {
                string label = sprintf("branch gone/%s", mode);
                hash<string, string> r = runChild("2", mode, "branch-gone");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                if (raceRan(r, 2, label)) {
                    # another thread of the process can take descriptor 0 between the simulated thread's close and the
                    # open (qore#8533): the open then gets a number above 2, the descriptors are not checked again, and
                    # the records of 0 and 1 are those of their first check, on the child's own null device (see
                    # branch gone-taken)
                    if (r."record 0" != "reopened") {
                        assertEq("open-null", r."record 0", label + ": descriptor 0 was checked once");
                        assertEq("open-null", r."record 1", label + ": descriptor 1 was checked once");
                        assertEq("1", r."branch gone-unused", label + ": descriptor 1 was identified once");
                        assertEq("open-other", r."record 2", label + ": descriptor 2 is the simulated thread's");
                    } else {
                        ++gone_ran;
                        assertEq("-1", r."branch gone-unused", label + ": the second identification of 1 failed");
                        assertEq("gone", r."record 1", label + ": descriptor 1 is recorded as gone, with no file");
                        assertTrue(foreign(r."record 1"), label + ": a gone descriptor is another thread's");
                        assertEq("open-other", r."record 2", label + ": descriptor 2 is the simulated thread's");
                    }
                    assertEq("race", r."is 2", label + ": descriptor 2 is still the other thread's");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
            }
            # as gone, and another thread then takes descriptor 0 (simulated): the open gets a number above 2, which is
            # closed, and the descriptors are not checked again, so the failing identification of descriptor 1 is not
            # reached
            {
                string label = sprintf("branch gone-taken/%s", mode);
                hash<string, string> r = runChild("2", mode, "branch-gone-taken");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                if (raceRan(r, 2, label) && r."branch race-retaken" == "1") {
                    ++gone_taken_ran;
                    assertEq("open-null", r."record 0", label + ": descriptor 0 was checked once");
                    assertEq("open-null", r."record 1", label + ": descriptor 1 was checked once");
                    assertEq("1", r."branch gone-unused", label + ": descriptor 1 was identified once");
                    assertEq("open-other", r."record 2", label + ": descriptor 2 is the simulated thread's");
                    assertEq("race", r."is 0", label + ": descriptor 0 is the other thread's");
                    assertEq("null", r."is 1", label + ": descriptor 1 is unchanged");
                    assertEq("race", r."is 2", label + ": descriptor 2 is still the other thread's");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
            }
            # the checks and the opens are interrupted (EINTR) and made again
            {
                string label = sprintf("branch eintr/%s", mode);
                hash<string, string> r = runChild("all", mode, "branch-eintr");
                assertEq("0", r."branch rc", label + ": the reopening succeeds");
                bool any_reopened;
                foreach int fd in ((0, 1, 2)) {
                    if (reopened(r, "record", fd, label)) {
                        any_reopened = True;
                        assertEq("null", r{"is " + fd}, sprintf("%s: descriptor %d is reopened", label, fd));
                        assertEq("True", r{"inherited " + fd}, sprintf("%s: descriptor %d is inherited", label, fd));
                    }
                }
                # the interrupted opens are made only for a descriptor that is reopened
                if (any_reopened) {
                    ++eintr_ran;
                    assertEq("0 0 -1", r."branch unused", label + ": the interruptions were met");
                }
                assertEq("none", r."branch next", label + ": no descriptor is left open");
            }
            # close-on-exec cannot be cleared: the reopening fails, with a message that says so, and the descriptor
            # stays open (close-on-exec) so that its number stays taken
            {
                string label = sprintf("branch setfd/%s", mode);
                hash<string, string> r = runChild("1", mode, "branch-setfd");
                # the fault is met only if descriptor 1 is still closed when it is checked (qore#8533)
                if (!reopened(r, "record", 1, label)) {
                    continue;
                }
                ++setfd_ran;
                assertEq("-1", r."branch rc", label + ": the reopening fails");
                assertEq("SANDBOX-STANDARD-DESCRIPTOR-ERROR", r."branch err", label + ": the error");
                assertEq("True", r."branch inheritable-msg", label + ": the message names the failure");
                assertEq("null", r."is 1", label + ": descriptor 1 is open on the null device");
                assertEq("False", r."inherited 1", label + ": descriptor 1 is left close-on-exec");
                assertEq("none", r."branch next", label + ": no other descriptor is left open");
            }
        }
        assertGt(0, race_ran, "branch race: the simulated thread took descriptor 0 in a run");
        assertGt(0, restart_ran, "branch restart: the simulated thread took descriptor 2 in a run");
        assertGt(0, gone_ran, "branch gone: the simulated thread took descriptor 2 in a run");
        assertGt(0, restart_taken_ran, "branch restart-taken: the simulated threads took descriptors 0-2 in a run");
        assertGt(0, gone_taken_ran, "branch gone-taken: the simulated threads took descriptors 0 and 2 in a run");
        assertGt(0, eintr_ran, "branch eintr: the interruptions were met in a run");
        assertGt(0, setfd_ran, "branch setfd: the fault of close-on-exec was met in a run");
    }

    #! returns True if the thread that the debug plan simulates took descriptor \a fd, which the reopening found
    #! closed, as the plan intends
    /** A descriptor that another thread of the process opens can hold the number for a moment (qore#8593):
        when it is checked, so that the reopening finds it open and the plan's thread is not simulated, or between
        the check and the simulated thread's open, which then gets a number above the standard descriptors, as the
        reopening opens nothing in between
    */
    private bool raceRan(hash<string, string> r, int fd, string label) {
        int opened = r."branch race-opened".toInt();
        if (opened == fd) {
            assertEq("0 0 -1", r."branch unused", label + ": the plan was used");
            return True;
        }
        if (opened == -1) {
            assertForeign(r{"record " + fd}, sprintf("%s: descriptor %d was found open on another thread's file",
                label, fd));
            assertEq(sprintf("0 0 %d", fd), r."branch unused", label + ": the simulated thread was not started");
        } else {
            assertGt(2, opened, sprintf("%s: the simulated thread's open got descriptor %d, or one above the "
                "standard descriptors", label, fd));
            assertEq("0 0 -1", r."branch unused", label + ": the plan was used");
            # another thread held the number at the simulated open, as nothing of the reopening's is open in between:
            # the reopening then reopened the number once that thread closed it, or found it open on that thread's
            # file and left it; either way the simulated thread's file is not on it
            *string state = r{"record " + fd};
            assertTrue(state == "reopened" || foreign(state), sprintf("%s: descriptor %d was reopened, or found "
                "open on another thread's file: %y", label, fd, state));
            if (state == "reopened") {
                assertEq("null", r{"is " + fd}, sprintf("%s: descriptor %d is reopened", label, fd));
            } else {
                assertNeq("null", r{"is " + fd}, sprintf("%s: descriptor %d is not the null device", label, fd));
            }
            assertNeq("race", r{"is " + fd}, sprintf("%s: descriptor %d is not the simulated thread's", label, fd));
        }
        return False;
    }

    #! a descriptor that another thread of the process holds on a closed standard number across the activation is
    #! left to the thread, which closes it afterwards; the next descriptor that the restricted code creates, by any
    #! API, still never takes the number, nor does a socket that the host creates once the sandbox is active
    #! (qore#8533); the null device is put on the number again by that move (qore#8540)
    transientTest() {
        # the cases whose null device on descriptor 1 was checked
        int moved;
        foreach string api in (TransientApis) {
            foreach string mode in (Modes) {
                hash<string, string> r = runChild("1", mode, "transient", api);
                string label = sprintf("closed 1 restricting/%s", mode);
                # a precondition: the thread puts its file on descriptor 1 with dup2(), so the number is never free
                # before it holds it
                assertEq("1", r."transient fd", sprintf("%s %s: the other thread holds descriptor 1 across the "
                    "activation", label, api));
                if (Option::HAVE_LIBRARY_DEBUGGING) {
                    assertEq("open-other", r."refill 1", sprintf("%s %s: the reopening found the other thread's "
                        "descriptor on 1 and left it", label, api));
                }
                assertEq("closed", r."transient close", sprintf("%s %s: the other thread closes it with the sandbox "
                    "active", label, api));
                assertNotStandard(sprintf("%s: %s", label, api), r{"pgm " + api});
                # a descriptor of the library created on the freed number is moved, and the null device put on the
                # number again (qore#8540); other threads of the child (the async I/O threads, the JIT compiler)
                # can hold the number with descriptors of the C library at that moment, so this is checked when the
                # record of the moves (debug builds) shows a move off it
                if (r."transient moves" && r."transient moves".toInt() > 0) {
                    assertEq("null", r."is 1", sprintf("%s %s: descriptor 1 is the null device again", label, api));
                    ++moved;
                }
            }
        }
        if (Option::HAVE_LIBRARY_DEBUGGING) {
            assertGt(0, moved, "a descriptor was moved off descriptor 1 in at least one of the cases");
        }
    }

    #! code that may not replace the manager of a Program is refused before the standard descriptors are reopened: the
    #! refused call leaves them, and their flags, as they were
    unauthorizedTest() {
        foreach string closed in (Closed) {
            foreach string mode in (Modes) {
                string label = sprintf("closed %s unauthorized/%s", closed, mode);
                hash<string, string> r = runChild(closed, mode, "unauthorized");
                assertEq("SANDBOX-ACCESS-ERROR", r."unauthorized result", label + ": the replacement is refused");
                # a reopening would leave the null device on a closed descriptor, which nothing else in the child
                # opens there; their flags would not show it reliably, as another thread of the process can hold a
                # descriptor on a closed number for a moment at any time (qore#8593)
                foreach int fd in (closedFds(closed)) {
                    assertNeq("null", r{"is " + fd}, sprintf("%s: descriptor %d was not reopened", label, fd));
                    assertTrue(exists r{"is " + fd}, sprintf("%s: descriptor %d was checked", label, fd));
                }
            }
        }
    }
}
