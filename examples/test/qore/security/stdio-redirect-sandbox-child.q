#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdio-redirect-sandbox.qtest (qore#8338): code in a given sandbox context calls the methods
# that the standard-stream guard covers, on the process-wide standard I/O objects and on File objects that share their
# descriptors; the result of each case is written to the file given as the first argument.  The parent starts this
# process with its standard streams on /dev/null, so the calls never reach a terminal; the process refuses to run if
# one of them is a terminal.

%modern
%no-child-restrictions

const CaseCode = "%modern
#! returns the process-wide standard I/O object of the given name
File sub std_obj(string name) {
    return name == \"stdin\" ? stdin : (name == \"stdout\" ? stdout : stderr);
}

#! returns the arguments of a method called in a case
list<auto> sub method_args(string method) {
    switch (method) {
        case \"setPos\": return (0,);
        case \"chown\": return (-1, -1);
        case \"setTerminalAttributes\": return (TCSANOW, new TermIOS());
        case \"setCharset\":
        case \"setEncoding\": return (\"ISO-8859-2\",);
        case \"open\":
        case \"open2\":
        case \"startPollRead\": return (\"/dev/null\",);
    }
    return ();
}

#! returns a new File of the caller, open on /dev/null
File sub own_file() {
    File f();
    f.open2(\"/dev/null\", O_RDONLY);
    return f;
}

#! runs one case and returns the error code of its exception, or \"done\"
/** @param kind the kind of the case
    @param name the standard I/O object of the case
    @param method the method called in the case
    @param given a File that the host made for the case
*/
string sub run_case(string kind, string name, string method, *File given) {
    try {
        switch (kind) {
            # a File of the caller is redirected onto a standard I/O object
            case \"redirect\": {
                own_file().redirect(std_obj(name));
                break;
            }
            # the same, then the method is called on the File
            case \"route\": {
                File f = own_file();
                f.redirect(std_obj(name));
                call_object_method_args(f, method, method_args(method));
                break;
            }
            # the method is called on the File that the host made
            case \"given\": {
                if (method == \"redirect\") {
                    given.redirect(own_file());
                } else {
                    call_object_method_args(given, method, method_args(method));
                }
                break;
            }
            # a File of the caller is redirected onto the File that the host made
            case \"target\": {
                own_file().redirect(given);
                break;
            }
            # the method is called on the standard I/O object
            case \"direct\": {
                if (method == \"FilePollOperation\") {
                    new FilePollOperation(std_obj(name), \"/dev/null\", True);
                } else {
                    call_object_method_args(std_obj(name), method, method_args(method));
                }
                break;
            }
            default:
                throw \"UNKNOWN-CASE\", kind;
        }
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

#! the methods that act on the open file description, the file or the terminal of the descriptor
const DescriptionMethods = ("setPos", "lock", "lockBlocking", "chown", "setTerminalAttributes");

#! the methods that act only on the object or its own descriptor
const LocalMethods = ("setCharset", "setEncoding", "setEncodingErrors", "setEventQueue", "open", "open2", "close",
    "redirect", "startPollRead");

#! the standard I/O objects
const StdObjects = ("stdin", "stdout", "stderr");

string out_path = ARGV[0];
string run_ctx = ARGV[1];

foreach File f in ((stdin, stdout, stderr)) {
    if (f.isTty()) {
        printf("the standard streams of this process must not be terminals\n");
        exit(1);
    }
}

# a manager for the context
*SandboxManager sm;
switch (run_ctx) {
    case "none":
        break;
    # a trusted (allow-all) manager
    case "trusted":
    # an isolation domain without a filesystem restriction
    case "isolation": {
        sm = new SandboxManager();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(True);
        if (run_ctx == "isolation") {
            sm.setIsolationDomain("i8338");
        }
        break;
    }
    # a restricting manager; "policy" runs each case in a system-policy capability of the host
    case "restricting":
    case "policy": {
        sm = new SandboxManager();
        sm.setFilesystemDefaultPolicy(True);
        break;
    }
    default:
        printf("unknown context %y\n", run_ctx);
        exit(1);
}

Program p(PO_NO_CHILD_PO_RESTRICTIONS);
if (sm) {
    p.setSandboxManager(sm);
}
# with "policy", the sandboxed code runs each case through the capability that it is given
p.parse(CaseCode + (run_ctx == "policy"
    ? "string sub run(code cap, string kind, string name, string method, *File given) {
        return cap(kind, name, method, given);
    }"
    : ""), "cases");

# the same cases in code that no sandbox governs, for the capability
Program host(PO_NO_CHILD_PO_RESTRICTIONS);
host.parse(CaseCode, "cases");
code cap = SandboxManager::createSystemPolicyCall(string sub (string kind, string name, string method, *File given) {
    return host.callFunction("run_case", kind, name, method, given);
});

#! returns the result of a case in the context
string sub run(string kind, string name, string method, *File given) {
    if (run_ctx == "policy") {
        return p.callFunction("run", cap, kind, name, method, given);
    }
    return p.callFunction("run_case", kind, name, method, given);
}

#! returns a File of the host, open on /dev/null, that shares the descriptor of stdin
File sub shared_with_stdin() {
    File g();
    g.open2("/dev/null", O_RDONLY);
    g.redirect(stdin);
    return g;
}

#! returns a File of the host that shares a description that stdin is redirected onto after the File joined it
File sub joined_before_stdin() {
    File h();
    h.open2("/dev/null", O_RDONLY);
    File t();
    t.open2("/dev/null", O_RDONLY);
    t.redirect(h);
    stdin.redirect(h);
    return t;
}

#! returns a File of the host that is redirected onto a standard stream and then reopened
File sub reopened_after_redirect() {
    File g = shared_with_stdin();
    g.open2("/dev/null", O_RDONLY);
    return g;
}

#! returns a new File of the host, open on /dev/null
File sub host_file() {
    File f();
    f.open2("/dev/null", O_RDONLY);
    return f;
}

#! the Files of the host made by redirects before and after a standard stream joins their description (qore#8347)
/** "chain1" and "chainh": t1 is redirected onto h and t2 onto t1, then stdin onto t2: h, t1 and t2 share stdin's
    description; "back": t is redirected onto h and h back onto t, then stdin onto h; "left": t is redirected onto h
    and then onto another File, then stdin onto h: t no longer shares the description; "pairA" and "pairB": a is
    redirected onto b, then stdin onto a: both share stdin's description; "splitA" and "splitB": a is redirected onto
    b, then a onto stdin: only a shares stdin's description
*/
File sub joined_file(string label) {
    switch (label) {
        case "chain1":
        case "chainh": {
            File h = host_file();
            File t1 = host_file();
            File t2 = host_file();
            t1.redirect(h);
            t2.redirect(t1);
            stdin.redirect(t2);
            return label == "chain1" ? t1 : h;
        }
        case "back": {
            File h = host_file();
            File t = host_file();
            t.redirect(h);
            h.redirect(t);
            stdin.redirect(h);
            return t;
        }
        case "left": {
            File h = host_file();
            File t = host_file();
            t.redirect(h);
            t.redirect(host_file());
            stdin.redirect(h);
            return t;
        }
        case "pairA":
        case "pairB": {
            File a = host_file();
            File b = host_file();
            a.redirect(b);
            stdin.redirect(a);
            return label == "pairA" ? a : b;
        }
        case "splitA":
        case "splitB": {
            File a = host_file();
            File b = host_file();
            a.redirect(b);
            a.redirect(stdin);
            return label == "splitA" ? a : b;
        }
    }
    throw "UNKNOWN-LABEL", label;
}

#! the labels of joined_file()
const JoinedLabels = ("chain1", "chainh", "back", "left", "pairA", "pairB", "splitA", "splitB");

list<string> lines;
foreach string name in (StdObjects) {
    lines += sprintf("redirect %s - %s", name, run("redirect", name, ""));
    foreach string m in (DescriptionMethods) {
        lines += sprintf("route %s %s %s", name, m, run("route", name, m));
        lines += sprintf("direct %s %s %s", name, m, run("direct", name, m));
    }
}
foreach string m in (DescriptionMethods) {
    lines += sprintf("given stdin %s %s", m, run("given", "stdin", m, shared_with_stdin()));
    lines += sprintf("joined stdin %s %s", m, run("given", "stdin", m, joined_before_stdin()));
    lines += sprintf("reopened stdin %s %s", m, run("given", "stdin", m, reopened_after_redirect()));
}
foreach string m in (LocalMethods) {
    lines += sprintf("given stdin %s %s", m, run("given", "stdin", m, shared_with_stdin()));
}
lines += sprintf("target stdin - %s", run("target", "stdin", "", shared_with_stdin()));
foreach string label in (JoinedLabels) {
    foreach string m in (DescriptionMethods) {
        lines += sprintf("given %s %s %s", label, m, run("given", "stdin", m, joined_file(label)));
    }
}

# code restricted from terminal I/O that is given the standard I/O objects by the host (it cannot name them itself)
Program noterm(PO_NO_TERMINAL_IO | PO_NO_CHILD_PO_RESTRICTIONS);
noterm.parse("%modern
string sub reopen(string method, File f) {
    try {
        switch (method) {
            case \"open\": f.open(\"/dev/null\"); break;
            case \"startPollRead\": f.startPollRead(\"/dev/null\"); break;
            case \"FilePollOperation\": new FilePollOperation(f, \"/dev/null\", True); break;
        }
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}", "noterm");
foreach string name in (StdObjects) {
    File o = name == "stdin" ? stdin : (name == "stdout" ? stdout : stderr);
    foreach string m in (("open", "startPollRead", "FilePollOperation")) {
        lines += sprintf("noterm %s %s %s", name, m, noterm.callFunction("reopen", m, o));
    }
}
# last: in code that the guard allows, these reopen the standard I/O objects
foreach string name in (StdObjects) {
    lines += sprintf("direct %s startPollRead %s", name, run("direct", name, "startPollRead"));
    lines += sprintf("direct %s FilePollOperation %s", name, run("direct", name, "FilePollOperation"));
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(join("\n", lines) + "\n");
f.close();
