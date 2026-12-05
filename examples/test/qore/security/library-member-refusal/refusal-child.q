#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of LibraryMemberRefusal.qc: Programs restricted from the functional domains that library members
# declare call them by each route and write the outcome of each call to a file, one line for each:
# <member>|<restriction>|<route>|<outcome>

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode of the Programs> <part> <result file> <directory for the files of the calls>

%modern
# the host creates the objects of debugger classes that the restricted code calls
%allow-debugger

%requires ./LibraryMemberRefusalCases.qm

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0];
int part = ARGV[1].toInt();
string result_path = ARGV[2];
string dir = ARGV[3];

File out();
out.open2(result_path, O_CREAT | O_WRONLY | O_TRUNC);

list<hash<MemberTarget>> targets = LibraryMemberRefusalCases::targets(part);
list<string> mods = LibraryMemberRefusalCases::modules(part);

# a Program restricted from all the domains of the part loads the modules first: library modules are parsed with
# their own options, whatever Program loads them first (qore#6874)
{
    int po = PO_NEW_STYLE;
    foreach hash<MemberTarget> t in (targets) {
        map po |= DomainOptions{$1}, t.domains, DomainOptions{$1};
    }
    Program first(po);
    first.disableParseOptions(PO_ALLOW_DEBUGGER);
    first.setExecMode(Modes{mode});
    foreach string mod in (mods) {
        try {
            first.loadModule(mod);
            out.printf("load|%s|ok\n", mod);
        } catch (hash<ExceptionInfo> ex) {
            out.printf("load|%s|%s: %s\n", mod, ex.err, ex.desc);
        }
    }
}

# the host creates the objects that the restricted code calls and the arguments of the calls
# the host may use the debugger only if a member of the part needs it, so that its objects are those of a Program with
# no more privileges than the unrestricted callers (see reflection-host)
Program host(PO_NEW_STYLE);
if (!(foldl $1 || $2, (map $1.debugger, targets))) {
    host.disableParseOptions(PO_ALLOW_DEBUGGER);
}
host.setExecMode(Modes{mode});
map host.loadModule($1), mods;
# a port that no socket listens on, which a connection request to is refused at once, held for the life of the child
# so that no other socket can take it; the sockets that hold it are kept until the child ends
# - Linux (and the other platforms): a socket that is explicitly bound and does not listen; the kernel refuses a
#   connection request to it, and never assigns an explicitly bound port as the local port of another connection, so
#   the connection of a call cannot connect to itself.  The local port of a connection does not do here: Linux can
#   assign the same local port to another outgoing connection whose address and port pair differs, so a call that
#   connects to that port could rarely be given it as its own local port and connect to itself
# - macOS: the local port of a connection on the loopback interface; macOS drops a connection request to a socket
#   that is bound and does not listen, so a connect waits for its timeout, but it refuses one to the local port of a
#   connection at once, and it never assigns a port that is in use as the local port of another connection
Socket refused_listener();
Socket refused_holder();
int port;
if (PlatformOS == "Darwin") {
    refused_listener.bind("127.0.0.1:0");
    refused_listener.listen();
    refused_holder.connect(sprintf("127.0.0.1:%d", refused_listener.getSocketInfo().port));
} else {
    refused_holder.bind("127.0.0.1:0");
}
port = refused_holder.getSocketInfo().port;
{
    string src = HostClasses{part} + "\n";
    foreach hash<MemberTarget> t in (targets) {
        src += sprintf("auto sub make_%d(hash<auto> h) { return %s; }\n", $#, t.make ?: "NOTHING");
    }
    host.parse(src, "host");
}

# the files of the calls
string qfile = dir + "/refusal-test.q";
File f();
f.open2(qfile, O_CREAT | O_WRONLY | O_TRUNC);
f.write("%modern\n");
f.close();
# a session file with a display expression, which is set when the file is loaded
string sessin = dir + "/session-in.yaml";
f.open2(sessin, O_CREAT | O_WRONLY | O_TRUNC);
f.write("settings:\n  displays:\n    - \"refusal-test\"\n");
f.close();
# a file whose first line has characters of more than one byte, which the column of a breakpoint is converted with
string vscfile = dir + "/vsc-source.q";
f.open2(vscfile, O_CREAT | O_WRONLY | O_TRUNC);
f.write("€€€€x = 1;\n");
f.close();
string cmdfile = dir + "/commands.txt";
f.open2(cmdfile, O_CREAT | O_WRONLY | O_TRUNC);
f.write("# no commands\n");
f.close();

#! returns the arguments of a call; each call has its own Program to end
hash<auto> sub make_h(hash<MemberTarget> t, string restriction, string route) {
    Program pgm(PO_NEW_STYLE);
    return {
        "dir": dir,
        "qfile": qfile,
        "cmdfile": cmdfile,
        "sessfile": sprintf("%s/session-%s-%s-%s.yaml", dir, t.member, restriction, route),
        "noscript": dir + "/no-such-script.q",
        "sessin": sessin,
        "vscfile": vscfile,
        # the name of qfile in dir, which is in the source search path
        "qname": basename(qfile),
        # a file and a directory that do not exist
        "missing": dir + "/missing",
        "pgmname": "refusal-test-program",
        "script": "%modern\n",
        # the Program that terminateProgram() ends, with its control object
        "program": pgm,
        "pgm": pgm.getProgram(),
        "url": sprintf("ws://127.0.0.1:%d", port),
        "json": "{}",
        "replopts": {"history_file": NOTHING},
        "runopts": {"no_banner": True},
    };
}

#! the text of each refusal: member -> restriction -> route -> text
hash<string, hash<string, hash<string, string>>> refusals;

#! calls the target by the route in a Program with the restriction; returns the outcome
/** The text of a refusal is kept in \a text; a call that changed the working directory gets \c ":cwd-changed",
    and the directory is restored
*/
string sub check(int i, hash<MemberTarget> t, string restriction, int po, string route, reference<*string> text) {
    string cwd = getcwd();
    string rv = check_intern(i, t, restriction, po, route, \text);
    if (getcwd() != cwd) {
        chdir(cwd);
        rv += ":cwd-changed";
    }
    return rv;
}

string sub check_intern(int i, hash<MemberTarget> t, string restriction, int po, string route,
        reference<*string> text) {
    Program p(po);
    # a Program inherits PO_ALLOW_DEBUGGER from this one
    if (!(po & PO_ALLOW_DEBUGGER)) {
        p.disableParseOptions(PO_ALLOW_DEBUGGER);
    }
    p.setExecMode(Modes{mode});
    try {
        p.loadModule(t.module);
    } catch (hash<ExceptionInfo> ex) {
        return "load:" + ex.err;
    }
    try {
        p.parse(LibraryMemberRefusalCases::route_code(t, route), route);
    } catch (hash<ExceptionInfo> ex) {
        text = refusal_text(t, route, ex);
        return normalize(t, route, "parse", ex);
    }
    hash<auto> h = make_h(t, restriction, route);
    auto o = host.callFunction("make_" + i, h);
    try {
        auto rv = p.callFunction("t", o, h);
        if (t.observe) {
            return rv;
        }
        if (t.dispatch{route}) {
            text = rv;
            return normalize_text(t, route, rv);
        }
        if (t.eval_result && rv.typeCode() == NT_HASH && (rv.error || rv.result.err)) {
            # the REPL's error, or the debugger's
            hash<auto> err = rv.error ?? rv.result;
            text = sprintf("%s (%s)", err.desc, err.err);
            return normalize_text(t, route, text);
        }
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        text = refusal_text(t, route, ex);
        return normalize(t, route, "run", ex);
    }
}

foreach hash<MemberTarget> t in (targets) {
    int i = $#;
    foreach hash<auto> r in (LibraryMemberRefusalCases::restrictions(t).pairIterator()) {
        foreach string route in (LibraryMemberRefusalCases::routes(t)) {
            *string text;
            out.printf("%s|%s|%s|%s\n", t.id, r.key, route, check(i, t, r.key, r.value, route, \text));
            if (exists text) {
                refusals{t.id}{r.key}{route} = text;
            }
            # a refusal of a missing file gives the same text as one of an existing file
            if (t.twin && r.key =~ /^no-/ && exists refusals{t.twin}{r.key}{route}) {
                out.printf("text|%s|%s|%s|%s\n", t.id, r.key, route,
                    text == refusals{t.twin}{r.key}{route} ? "same" : sprintf("differs: %y", text));
            }
        }
    }
}
# a restricted debugger that debugs a program of its own, run to its first statement: the source that the stop and the
# thread/source command give
if (part == 3) {
    string code = ReadOnlyFile::readTextFile(get_script_dir() + "/paused-source.q");
    hash<string, string> paths = {"qfile": qfile, "missing": dir + "/missing-paused.q"};
    hash<string, hash<string, string>> threads;
    foreach hash<auto> r in (PausedRestrictions.pairIterator()) {
        Program p(r.value);
        p.setExecMode(Modes{mode});
        p.loadModule("DebugUtil");
        p.loadModule("DebugProgramControl");
        p.parse(code, "paused-source");
        foreach hash<auto> c in (PausedCases.pairIterator()) {
            string outcome;
            try {
                hash<auto> rv = p.callFunction(c.value[0], paths{c.value[1]});
                outcome = normalize_paused(rv.event) + "|" + normalize_paused(rv.thread);
                threads{c.key}{r.key} = rv.thread ?? "";
            } catch (hash<ExceptionInfo> ex) {
                outcome = sprintf("EXCEPTION %s: %s", ex.err, ex.desc);
            }
            out.printf("paused|%s|%s|%s\n", c.key, r.key, outcome);
            # a refusal for a missing file gives the same text as for an existing one
            if (r.key =~ /^no-/ && PausedTwins{c.key} && exists threads{PausedTwins{c.key}}{r.key}) {
                out.printf("text|paused %s|%s|thread/source|%s\n", c.key, r.key,
                    threads{c.key}{r.key} == threads{PausedTwins{c.key}}{r.key} ? "same" : "differs");
            }
        }
    }
}
out.close();
