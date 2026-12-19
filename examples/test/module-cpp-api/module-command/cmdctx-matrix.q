%modern
%no-child-restrictions

# the program of module-command-context.qtest: every case prints one line, which the test compares in every execution
# mode and as a qcc executable; the modules cmdctxaware and cmdctxlegacy (examples/test/module-cpp-api/module-command)
# must be in the module path

#! the Program code that issues a command to the Program it runs in
const IssueOwnCode = "%modern
%requires CmdCtxUser
%requires cmdctxaware
public string sub caller_by_module() {
    return CmdCtxUser::caller();
}
public string sub caller_own() {
    return CmdCtxAware::caller();
}
public sub issue_by_module(string mod, string cmd) {
    CmdCtxUser::issue(mod, cmd);
}
public sub issue_own(string mod, string cmd) {
    Program::issueModuleCmd(mod, cmd);
}
";

#! the Program code that issues a command to the Program it runs in, and to a Program that it is given
/** Program::issueModuleCmd() on a Program object is in the EMBEDDED_LOGIC functional domain, so a Program with
    PO_NO_EMBEDDED_LOGIC cannot parse this code (qore#9125); the static Program::issueModuleCmd() that issue_own() uses
    is exempt
*/
const IssueCode = IssueOwnCode + "public sub issue_to(Program target, string mod, string cmd) {
    target.issueModuleCmd(mod, cmd);
}
";

#! returns what to print for an exception: its code, with the result that the thread and outside commands report
string sub describe(hash<ExceptionInfo> ex) {
    return ex.err =~ /^CMDCTX-(THREAD|OUTSIDE)$/ ? ex.err + "=" + (ex.desc =~ x/^(\w+)/)[0] : ex.err;
}

#! runs a command in the current Program and returns "ok" or the exception code
string sub issue(string mod, string cmd) {
    try {
        Program::issueModuleCmd(mod, cmd);
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return describe(ex);
    }
}

#! returns the history that a module recorded (and clears it)
string sub history(string mod) {
    try {
        Program::issueModuleCmd(mod, "log");
        return "?";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == "CMDCTX-LOG" ? (ex.desc =~ x/^([^:]*)/)[0] ?? "" : ex.err;
    }
}

#! creates a Program with the given parse options that has the issuing functions in \a code
Program sub make_program(int po = 0, string code = IssueCode) {
    Program p(po);
    p.parse(code, "issue-code");
    return p;
}

#! runs a command in \a p, which issues it to itself, and returns "ok" or the exception code
string sub issue_in(Program p, string mod, string cmd) {
    try {
        p.callFunction("issue_own", mod, cmd);
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return describe(ex);
    }
}

#! runs a command in \a p through module code, which issues it to its own Program, and returns "ok" or the exception code
string sub issue_via_module(Program p, string mod, string cmd) {
    try {
        p.callFunction("issue_by_module", mod, cmd);
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return describe(ex);
    }
}

#! parses a directive in a new Program and returns "ok" or the exception code
string sub parse_cmd(string src) {
    try {
        Program p();
        p.parse(src, "directive");
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# trusted code
printf("01 trusted, own Program:      %s | %s\n", issue("cmdctxaware", "record"), history("cmdctxaware"));
{
    Program t();
    string result = "ok";
    try {
        t.issueModuleCmd("cmdctxaware", "record");
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    printf("02 trusted, other Program:    %s | %s\n", result, history("cmdctxaware"));
}

# %module-cmd
printf("03 parse, no restriction:     %s | %s\n", parse_cmd("%module-cmd(cmdctxaware) record\n"),
    history("cmdctxaware"));
printf("04 parse, restricted before:  %s | %s\n", parse_cmd("%no-filesystem\n%module-cmd(cmdctxaware) record\n"),
    history("cmdctxaware"));
printf("05 parse, restricted after:   %s | %s\n", parse_cmd("%module-cmd(cmdctxaware) record\n%no-filesystem\n"),
    history("cmdctxaware"));

# restricted code
{
    Program r = make_program(PO_NO_FILESYSTEM);
    printf("06 restricted, record:        %s | %s\n", issue_in(r, "cmdctxaware", "record"), history("cmdctxaware"));
    printf("07 restricted, path:          %s\n", issue_in(r, "cmdctxaware", "path"));
    printf("08 restricted, code:          %s\n", issue_in(r, "cmdctxaware", "code"));
    printf("09 restricted, thread:        %s\n", issue_in(r, "cmdctxaware", "thread"));
    printf("10 restricted, nested:        %s | %s\n", issue_in(r, "cmdctxaware", "nested"),
        history("cmdctxaware"));
}
{
    Program r = make_program(PO_NO_UNCONTROLLED_APIS);
    printf("11 no-uncontrolled, code:     %s\n", issue_in(r, "cmdctxaware", "code"));
    printf("12 no-uncontrolled, path:     %s\n", issue_in(r, "cmdctxaware", "path"));
    printf("13 no-uncontrolled, thread:   %s\n", issue_in(r, "cmdctxaware", "thread"));
}
{
    # the code that issues a command to another Program object is refused to it at parse time (row 57)
    Program r = make_program(PO_NO_EMBEDDED_LOGIC, IssueOwnCode);
    printf("14 no-embedded-logic, code:   %s\n", issue_in(r, "cmdctxaware", "code"));
}
printf("15 trusted, code and path:    %s %s\n", issue("cmdctxaware", "code"), issue("cmdctxaware", "path"));
printf("16 trusted, thread:           %s\n", issue("cmdctxaware", "thread"));
printf("17 outside a handler:         %s\n", issue("cmdctxaware", "outside"));

# a restricted Program issues a command to a trusted Program: refused by the target's lack of restrictions
{
    Program r = make_program(PO_NO_FILESYSTEM);
    Program t();
    string result = "ok";
    try {
        r.callFunction("issue_to", t, "cmdctxaware", "record");
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    printf("18 restricted to trusted:     %s | %s\n", result, history("cmdctxaware"));
}

# a module that does not declare that its handler honors the restrictions of the issuer
printf("19 legacy, trusted:           %s | %s\n", issue("cmdctxlegacy", "record"), history("cmdctxlegacy"));
{
    Program r = make_program(PO_NO_FILESYSTEM);
    printf("20 legacy, restricted:        %s | %s\n", issue_in(r, "cmdctxlegacy", "record"), history("cmdctxlegacy"));
}
printf("21 legacy, parse, plain:      %s | %s\n", parse_cmd("%module-cmd(cmdctxlegacy) record\n"),
    history("cmdctxlegacy"));
printf("22 legacy, parse, restricted: %s | %s\n", parse_cmd("%no-filesystem\n%module-cmd(cmdctxlegacy) record\n"),
    history("cmdctxlegacy"));
printf("23 legacy, parse, after:      %s | %s\n", parse_cmd("%module-cmd(cmdctxlegacy) record\n%no-filesystem\n"),
    history("cmdctxlegacy"));

# sandboxed code: a Program that a sandbox governs
{
    Program s = make_program();
    SandboxManager sm();
    s.setSandboxManager(sm);
    printf("24 sandboxed, record:         %s | %s\n", issue_in(s, "cmdctxaware", "record"), history("cmdctxaware"));
    printf("25 sandboxed, code:           %s\n", issue_in(s, "cmdctxaware", "code"));
    printf("26 sandboxed, path:           %s\n", issue_in(s, "cmdctxaware", "path"));
    printf("27 sandboxed, thread:         %s\n", issue_in(s, "cmdctxaware", "thread"));
    printf("28 sandboxed, legacy:         %s | %s\n", issue_in(s, "cmdctxlegacy", "record"), history("cmdctxlegacy"));
    Program t();
    string result = "ok";
    try {
        s.callFunction("issue_to", t, "cmdctxaware", "record");
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    printf("29 sandboxed to trusted:      %s | %s\n", result, history("cmdctxaware"));
}

# module code that issues a command: the restrictions of the caller reach it as they reach any module code: through the
# sandbox that governs the caller (and a sandboxed Program), not through the parse options of the caller
{
    Program s = make_program();
    SandboxManager sm();
    s.setSandboxManager(sm);
    printf("30 sandboxed, via module:     %s | %s\n", issue_via_module(s, "cmdctxaware", "record"),
        (history("cmdctxaware") =~ x/(sandboxed=\d)/)[0]);
    printf("31 sandboxed, via module, code: %s\n", issue_via_module(s, "cmdctxaware", "code"));
    printf("32 sandboxed, via module, legacy: %s\n", issue_via_module(s, "cmdctxlegacy", "record"));
    # a parse option of the caller does not restrict module code (it is the sandbox that governs it)
    Program r = make_program(PO_NO_UNCONTROLLED_APIS);
    printf("33 restricted, via module:    %s | %s\n", issue_via_module(r, "cmdctxaware", "record"),
        (history("cmdctxaware") =~ x/(sandboxed=\d)/)[0]);
    printf("34 restricted, via module, code: %s\n", issue_via_module(r, "cmdctxaware", "code"));
}

#! loads a module whose source has a %module-cmd directive into a new Program, and returns "ok" or the exception code
string sub load_in_program(string name, int po, bool sandboxed) {
    try {
        Program p(po | PO_NEW_STYLE);
        if (sandboxed) {
            SandboxManager sm();
            p.setSandboxManager(sm);
        }
        p.parse("%requires " + name + "\n", "load");
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the directive in the source of a module is library code: it is judged by the module's own Program (and the sandbox
# that governs the loader as for any library module), not by the parse options of the code that loads the module
printf("35 module directive, trusted loader:      %s | %s\n", load_in_program("CmdCtxDirectiveA", 0, False),
    history("cmdctxaware"));
printf("36 module directive, no-filesystem loader: %s | %s\n",
    load_in_program("CmdCtxDirectiveB", PO_NO_FILESYSTEM, False), history("cmdctxaware"));
printf("37 module directive, sandboxed loader:    %s | %s\n", load_in_program("CmdCtxDirectiveC", 0, True),
    history("cmdctxaware"));
# a module from the module path is library code even for a loader that forbids uncontrolled APIs
printf("38 library module, code directive:        %s\n", load_in_program("CmdCtxDirectiveG", PO_NO_UNCONTROLLED_APIS, False));

# a module that the loader chose by a path of its own is not library code: its directive is issued by the loader's code
# and is judged by the loader's restrictions
string dir = ENV.CMDCTX_CHOSEN_DIR ?? (get_script_dir() + "/../module-command-chosen");
printf("39 path-chosen module, restricted:        %s\n",
    load_in_program(dir + "/CmdCtxDirectiveD.qm", PO_NO_UNCONTROLLED_APIS, False));
printf("40 path-chosen module, trusted:           %s\n", load_in_program(dir + "/CmdCtxDirectiveF.qm", 0, False));

# library module code that issues a command that needs the filesystem, for a caller that has PO_NO_FILESYSTEM: only the
# sandbox restricts library module code at run time, so the command is not refused (the same command issued by the
# code of the caller itself is)
{
    Program fs = make_program(PO_NO_FILESYSTEM);
    printf("41 no-filesystem, via module, path: %s\n", issue_via_module(fs, "cmdctxaware", "path"));
    printf("42 no-filesystem, own code, path:   %s\n", issue_in(fs, "cmdctxaware", "path"));
}

#! calls a function of IssueCode that returns what CmdCtxAware::caller() says
string sub caller_in(Program p, string func) {
    try {
        return p.callFunction(func);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the restrictions of the caller of a module function: library module code has none but the sandbox (the options of
# its Program are only what it inherited from the loader), the code of the caller itself has its own
{
    Program fs = make_program(PO_NO_FILESYSTEM);
    printf("43 caller, no-filesystem, via module: %s\n", caller_in(fs, "caller_by_module"));
    printf("44 caller, no-filesystem, own code:   %s\n", caller_in(fs, "caller_own"));
    Program t = make_program();
    printf("45 caller, trusted, via module:       %s\n", caller_in(t, "caller_by_module"));
    printf("46 caller, trusted, own code:         %s\n", caller_in(t, "caller_own"));
    Program s = make_program();
    SandboxManager sm();
    s.setSandboxManager(sm);
    printf("47 caller, sandboxed, via module:     %s\n", caller_in(s, "caller_by_module"));
    printf("48 caller, sandboxed, own code:       %s\n", caller_in(s, "caller_own"));
    Program n = make_program(PO_NO_UNCONTROLLED_APIS);
    printf("49 caller, no-uncontrolled, via module: %s\n", caller_in(n, "caller_by_module"));
}

# a sandbox that a host attaches to trusted code only for its interrupts or limits, and that allows uncontrolled APIs
# (SandboxManager::setUncontrolledApiPolicy()): its code does not issue commands as sandboxed code
{
    Program a = make_program();
    SandboxManager sm();
    # a sandbox that trusts the code with uncontrolled APIs also allows the file system and the
    # network: a policy that restricts them refuses the uncontrolled APIs whose modules do not
    # enforce them (qore#7832 step 1, David's decision of 2026-11-28)
    sm.setUncontrolledApiPolicy(True);
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setNetworkBindDefaultPolicy(True);
    a.setSandboxManager(sm);
    printf("50 trusting sandbox, record:   %s | %s\n", issue_in(a, "cmdctxaware", "record"), history("cmdctxaware"));
    printf("51 trusting sandbox, code:     %s\n", issue_in(a, "cmdctxaware", "code"));
    printf("52 trusting sandbox, legacy:   %s\n", issue_in(a, "cmdctxlegacy", "record"));
    printf("53 trusting sandbox, caller via module: %s\n", caller_in(a, "caller_by_module"));
}

# a Program that sandboxed code creates with no sandbox of its own stays sandboxed: no governing sandbox trusts it
string sub child_of(*SandboxManager sm) {
    Program parent(PO_NEW_STYLE);
    if (sm) {
        parent.setSandboxManager(sm);
    }
    parent.parse("Program sub make_child(string src) { Program c(PO_NEW_STYLE); c.parse(src, \"child\"); return c; }",
        "child-maker");
    Program child = parent.callFunction("make_child", IssueCode);
    string rv = issue_in(child, "cmdctxaware", "record");
    return sprintf("%s | %s", rv, (history("cmdctxaware") =~ x/(sandboxed=\d)/)[0] ?? history("cmdctxaware"));
}
{
    printf("54 child of restricted code:     %s\n", child_of(new SandboxManager()));
    SandboxManager trusting();
    # a sandbox that trusts the code with uncontrolled APIs also allows the file system and the
    # network: a policy that restricts them refuses the uncontrolled APIs whose modules do not
    # enforce them (qore#7832 step 1, David's decision of 2026-11-28)
    trusting.setUncontrolledApiPolicy(True);
    trusting.setFilesystemDefaultPolicy(True);
    trusting.setNetworkDefaultPolicy(True);
    trusting.setNetworkBindDefaultPolicy(True);
    printf("55 child of trusting sandbox:    %s\n", child_of(trusting));
}

# parse options still restrict: a Program with PO_NO_UNCONTROLLED_APIS is restricted whatever its sandbox allows
{
    Program n = make_program(PO_NO_UNCONTROLLED_APIS);
    SandboxManager sm();
    # a sandbox that trusts the code with uncontrolled APIs also allows the file system and the
    # network: a policy that restricts them refuses the uncontrolled APIs whose modules do not
    # enforce them (qore#7832 step 1, David's decision of 2026-11-28)
    sm.setUncontrolledApiPolicy(True);
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setNetworkBindDefaultPolicy(True);
    n.setSandboxManager(sm);
    printf("56 trusting sandbox, no-uncontrolled: %s | %s\n", issue_in(n, "cmdctxaware", "record"),
        history("cmdctxaware"));
}

# code restricted from embedded logic cannot issue a command to a Program object, not even its own (qore#9125): the
# code is refused at parse time
{
    string result = "ok";
    try {
        make_program(PO_NO_EMBEDDED_LOGIC);
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err + (ex.desc =~ /Program::issueModuleCmd\(\)/ ? " (Program::issueModuleCmd())" : " (?)");
    }
    printf("57 no-embedded-logic, Program object: %s\n", result);
}
