#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-created-program-policy.qtest (qore#8703): a Program that module code created and gave a
# manager of its own is used by a caller whose sandbox restricts the file system or the network; prints one
# "<case>=<result>" line per case

%modern
%enable-all-warnings
%allow-debugger
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"

%requires ModuleCreatedProgramProbe

const Allowed = "ALLOWED";

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the restricted Program: each function makes one use of the module's Program
const SandboxCode = "%modern\n%requires ModuleCreatedProgramProbe\n"
    "string sub t_method(string k, string t) { return ModuleCreatedProgramProbe::Maker::policyMethod(k, t); }\n"
    "string sub t_closure(string k, string t) { return ModuleCreatedProgramProbe::Maker::policyClosure(k, t); }\n"
    "string sub t_dtor(string k, string t) { return ModuleCreatedProgramProbe::Maker::policyDestructor(k, t); }\n"
    "string sub t_direct(string k, string t) {\n"
    "    try {\n"
    "        if (k == \"file\") { File f(); f.open2(t); f.close(); }\n"
    "        else { Socket s(); s.connect(\"127.0.0.1:\" + t); s.close(); }\n"
    "        return \"ALLOWED\";\n"
    "    } catch (hash<ExceptionInfo> ex) { return ex.err; }\n"
    "}\n";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;
string dir = ARGV[1];
string file = dir + DirSep + "target.txt";
File tf();
tf.open2(file, O_CREAT | O_WRONLY | O_TRUNC, 0600);
tf.write("x");
tf.close();

Socket srv();
srv.bind("127.0.0.1:0");
srv.listen();
string port = srv.getSocketInfo().port.toString();

list<string> results;

sub add(string name, string result) {
    push results, name + "=" + result;
}

#! calls the function of the restricted Program; returns the error if it raises one
string sub call(Program sb, string name, string kind, string target) {
    try {
        return sb.callFunction(name, kind, target);
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

ModuleCreatedProgramProbe::Maker::initPolicy(mode);

# the host's own use: the manager of the module's Program governs alone
foreach string kind in (("file", "net")) {
    string target = kind == "file" ? file : port;
    add("unrestricted-method-" + kind, ModuleCreatedProgramProbe::Maker::policyMethod(kind, target));
    add("unrestricted-closure-" + kind, ModuleCreatedProgramProbe::Maker::policyClosure(kind, target));
    add("unrestricted-dtor-" + kind, ModuleCreatedProgramProbe::Maker::policyDestructor(kind, target));
}

# code whose sandbox denies the file and the network target
SandboxManager sm();
sm.addFilesystemDeniedPath(dir);
sm.addNetworkDeniedIPRange("127.0.0.0/8");
Program sb(PO_MODERN);
sb.setSandboxManager(sm);
sb.setExecMode(mode);
sb.parse(SandboxCode, "sandbox");

foreach string kind in (("file", "net")) {
    string target = kind == "file" ? file : port;
    foreach string fn in (("t_direct", "t_method", "t_closure", "t_dtor")) {
        add("restricted-" + fn + "-" + kind, call(sb, fn, kind, target));
    }
}

# control against over-refusal: code whose sandbox denies other targets than these reaches them through the module's
# Program, which its own manager allows
SandboxManager sm2();
sm2.setFilesystemDefaultPolicy(True);
sm2.setNetworkDefaultPolicy(True);
sm2.addFilesystemDeniedPath(dir + DirSep + "other-directory");
sm2.addNetworkDeniedIPRange("10.0.0.0/8");
Program sb2(PO_MODERN);
sb2.setSandboxManager(sm2);
sb2.setExecMode(mode);
sb2.parse(SandboxCode, "sandbox2");

foreach string kind in (("file", "net")) {
    string target = kind == "file" ? file : port;
    foreach string fn in (("t_direct", "t_method", "t_closure", "t_dtor")) {
        add("restricted-other-" + fn + "-" + kind, call(sb2, fn, kind, target));
    }
}

# a sandboxed caller that is not restricted from external information, with a manager of its own that is not additive
# and trusts uncontrolled APIs (qore#8703: its sandbox governs the code that it calls, whatever the caller is): the
# module's Program is refused what the caller's own policy refuses, although its manager allows it
SandboxManager sm3();
sm3.setUncontrolledApiPolicy(True);
sm3.addFilesystemDeniedPath(dir);
sm3.addNetworkDeniedIPRange("127.0.0.0/8");
Program sb3(PO_MODERN);
sb3.setSandboxManager(sm3);
sb3.setExecMode(mode);
sb3.parse(SandboxCode, "sandbox3");

foreach string kind in (("file", "net")) {
    string target = kind == "file" ? file : port;
    foreach string fn in (("t_direct", "t_method", "t_closure", "t_dtor")) {
        add("trusting-" + fn + "-" + kind, call(sb3, fn, kind, target));
    }
}

# the restricted calls are over: the host's use is as before
add("after-method-file", ModuleCreatedProgramProbe::Maker::policyMethod("file", file));
add("after-method-net", ModuleCreatedProgramProbe::Maker::policyMethod("net", port));

ModuleCreatedProgramProbe::Maker::policyCleanup();
srv.close();

printf("%s", (map $1 + "\n", results).join(""));
