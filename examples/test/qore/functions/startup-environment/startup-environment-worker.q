#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The read-only copy of the environment at library initialization (qore#8215): get_startup_environment() returns the
# environment that the process was started with, also after the environment, ENV and the copies returned were
# changed; code restricted from external information is refused it.  Run by startup-environment.qtest in an
# environment that it controls (env -i), so the process's environment has only the variables that the test gives;
# the worker prints only the values of the test's own variables, and a digest of the rest.
#
# usage: startup-environment-worker.q <execution mode of the Programs: ast|ir|jit|tiered>

%modern
%no-child-restrictions

#! the prefix of the test's own variables
const Prefix = "QORE_TEST_STARTUP_ENV_";

#! the execution modes of the Programs that the worker creates, which do not take the process's
const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};
ExecMode mode = Modes{ARGV[0] ?? "ast"};

#! returns the test's own variables of a hash, one line each, and the digest of all its variables
/** The names that start with two underscores, which the platform reserves (a system library of macOS can add such a
    variable to the environment of a process when it is loaded), are left out of the digest
*/
string sub show(string label, hash<auto> env) {
    list<string> lines = ();
    # the variables are only the ones that the test passed to the process
    list<string> names = select sort(keys env), !$1.equalPartial("__");
    foreach string key in (names) {
        if (key.equalPartial(Prefix)) {
            lines += sprintf("%s %s=%y", label, key, env{key});
        }
    }
    string all = foldl $1 + $2, (map sprintf("%s=%s\n", $1, env{$1}), names) ?? "";
    lines += sprintf("%s digest=%s", label, SHA256(all));
    return lines.join("\n");
}

#! a function that runs in the worker's execution mode
hash<string, string> sub startup() {
    return get_startup_environment();
}

# change the environment before the copy is read for the first time: a variable changed, one removed, one added; the
# copy was made when the library was initialized, before the worker ran
setenv(Prefix + "A", "changed");
unsetenv(Prefix + "C");
setenv(Prefix + "NEW", "added");
# live-provider-optin: the test's own variables, no credential
printf("getenv A=%y C=%y NEW=%y\n", getenv(Prefix + "A"), getenv(Prefix + "C"), getenv(Prefix + "NEW"));

hash<string, string> start = startup();
printf("type=%s\n", start.fullType());
printf("%s\n", show("start", start));
# the Program's ENV was made from the same copy of the environment when the Program was created
printf("env-equal=%y\n", start == ENV);

# change the Program's copy of the environment
# live-provider-optin: a write of the test's own variable in the Program's ENV, no credential
ENV{Prefix + "B"} = "env-changed";
# change a copy that was returned
start{Prefix + "A"} = "copy-changed";
remove start{Prefix + "B"};
printf("%s\n", show("after", startup()));

# from several threads at once
{
    Counter gate(1);
    Queue results();
    for (int i = 0; i < 4; ++i) {
        background sub () {
            gate.waitForZero();
            bool same = True;
            for (int j = 0; j < 200; ++j) {
                same = same && get_startup_environment(){Prefix + "A"} == "alpha";
            }
            results.push(same);
        }();
    }
    gate.dec();
    bool all = True;
    for (int i = 0; i < 4; ++i) {
        all = all && results.get();
    }
    printf("threads=%y\n", all);
}

# code restricted from external information
{
    Program noext(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    noext.setExecMode(mode);
    try {
        noext.parse("%modern\nhash<auto> sub f() { return get_startup_environment(); }", "noext");
        printf("noext-parse=parsed\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("noext-parse=%s\n", ex.err);
    }

    Program dyn(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    dyn.setExecMode(mode);
    dyn.parse("%modern\nauto sub f() { try { return call_function('get_startup_environment'); } "
        "catch (hash<ExceptionInfo> ex) { return ex.err; } }
auto sub lent(Program p) { try { return p.callFunction('get'); } catch (hash<ExceptionInfo> ex) { return ex.err; } }",
        "dyn");
    printf("noext-dynamic=%y\n", dyn.callFunction("f"));

    # a host Program lent to the restricted code answers as for it
    Program host(PO_NEW_STYLE);
    host.setExecMode(mode);
    host.parse("%modern\nauto sub get() { return get_startup_environment(){'" + Prefix + "A'}; }", "host");
    printf("host=%y\n", host.callFunction("get"));
    printf("noext-lent=%y\n", dyn.callFunction("lent", host));
}
