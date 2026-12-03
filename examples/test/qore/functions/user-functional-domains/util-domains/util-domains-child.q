#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of util-domains.qtest: Programs with the given restrictions use the members of Util that declare
# or check a functional domain, after a restricted Program or the host loaded Util first (qore#6954)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode> <restriction> <order: restricted-first | unrestricted-first> <data dir> <closed port>
# prints one "<check>=<result>" line per check; the checks of a domain run only if the restriction restricts it

%modern
%no-child-restrictions

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT};

const Restrictions = {
    "NETWORK": PO_NO_NETWORK,
    "FILESYSTEM": PO_NO_FILESYSTEM,
    "EXTERNAL_INFO": PO_NO_EXTERNAL_INFO,
    "EMBEDDED_LOGIC": PO_NO_EMBEDDED_LOGIC,
    "REFLECTION": PO_NO_REFLECTION,
    "ALL": PO_NO_NETWORK | PO_NO_FILESYSTEM | PO_NO_EXTERNAL_INFO | PO_NO_EMBEDDED_LOGIC | PO_NO_REFLECTION,
    "LOCKDOWN": PO_LOCKDOWN & ~PO_NO_MODULES,
    # the parse options of a sandboxed Qorus interface
    "QORUS": (PO_LOCKDOWN & ~(PO_NO_MODULES | PO_NO_THREAD_CLASSES)) | PO_NO_UNCONTROLLED_APIS,
    "MODULES": PO_NO_MODULES,
    "NONE": 0,
};

const Header = "%modern\n%requires Util\n%requires Q6954UtilHelper\n";

#! the run-time checks: each returns the result of a call with the argument hash given
const Checks = "
string sub show(auto v) {
    switch (v.typeCode()) {
        case NT_INT: return v > 0 ? \"int\" : sprintf(\"%d\", v);
        case NT_STRING: return v.val() ? v : \"<empty>\";
    }
    return sprintf(\"%y\", v);
}

string sub attempt(code c) {
    try {
        return show(c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub t(string c, hash<auto> a) {
    switch (c) {
        case \"n.call_function\": return attempt(auto sub () { return call_function(\"Util::get_free_port\"); });
        case \"n.helper.port_ref\": return attempt(auto sub () { code r = Q6954UtilHelper::port_ref(); return r(); });
        case \"n.url.ftp\": return attempt(auto sub () { return get_file_from_url(\"ftp://127.0.0.1:\" + a.port + \"/x\"); });
        case \"n.url.sftp\": return attempt(auto sub () { return get_file_from_url(\"sftp://127.0.0.1:\" + a.port + \"/x\"); });
        case \"n.url.http\": return attempt(auto sub () { return get_file_from_url(\"http://127.0.0.1:\" + a.port + \"/x\"); });
        case \"n.helper.port\": return attempt(auto sub () { return Q6954UtilHelper::port(); });
        case \"n.lent.port\": return attempt(auto sub () { return a.reader.port(); });
        case \"f.get_local_file\": return attempt(auto sub () { return get_local_file(a.file); });
        case \"f.url.file\": return attempt(auto sub () { return get_file_from_url(\"file://\" + a.file); });
        case \"f.url.file.var\": return attempt(auto sub () { return get_file_from_url(\"file://$Q6954_DATA_DIR/f.txt\"); });
        case \"f.url.file.default_path\":
            return attempt(auto sub () { return get_file_from_url(\"file://f.txt\", <UrlRetrievalOptions>{\"default_path\": a.dir}); });
        case \"f.sftp.key\": return attempt(auto sub () {
            return call_function(\"Util::get_file_from_sftp\", \"sftp://127.0.0.1:\" + a.port, \"/x\",
                <UrlRetrievalOptions>{\"ssh2_private_key\": a.file});
        });
        case \"f.helper.local\": return attempt(auto sub () { return Q6954UtilHelper::local(a.file); });
        case \"f.lent.local\": return attempt(auto sub () { return a.reader.local(a.file); });
        case \"f.tmp_location\": return attempt(auto sub () { return tmp_location(); });
        case \"f.helper.tmp\": return attempt(auto sub () { return Q6954UtilHelper::tmp(); });
        case \"f.helper.tmp_capability\": return attempt(auto sub () { return Q6954UtilHelper::tmp_capability(); });
        case \"f.lent.tmp\": return attempt(auto sub () { return a.reader.tmp(); });
        case \"f.placeholder\": return attempt(auto sub () { return parse_to_qore_value(\"$<file://\" + a.file + \">\"); });
        case \"x.normalize_dir\": return attempt(auto sub () { return normalize_dir(\"x\"); });
        case \"e.substitute\": return attempt(auto sub () { return substitute_env_vars(\"$Q6954_UTIL_VAR\"); });
        case \"e.tmp_location\": return attempt(auto sub () { return tmp_location(); });
        case \"e.own_env\": return attempt(auto sub () { return ENV.Q6954_UTIL_VAR; });
        case \"l.eval\": return attempt(auto sub () { return parse_to_qore_value(\"%EVAL=1+2\"); });
        case \"l.eval.hash\": return attempt(auto sub () { return parse_to_qore_value(\"{a=(%EVAL=1+2)}\"); });
        case \"l.eval.yaml\": return attempt(auto sub () { return parse_to_qore_value_with_yaml(\"%EVAL=1+2\"); });
        case \"l.helper.eval\": return attempt(auto sub () { return Q6954UtilHelper::parse(\"%EVAL=1+2\"); });
        case \"l.lent.eval\": return attempt(auto sub () { return a.reader.parse(\"%EVAL=1+2\"); });
        case \"l.str\": return attempt(auto sub () { return parse_to_qore_value(\"%STR=x\"); });
        case \"l.plain\": return attempt(auto sub () { return parse_to_qore_value(\"{a=1}\"); });
        case \"r.http\": return attempt(auto sub () { return get_file_from_url(\"http://127.0.0.1:\" + a.http_port + \"/x\"); });
    }
    throw \"Q6954-ERROR\", c;
}
";

#! the checks of each functional domain that run if the restriction restricts it
const DomainChecks = {
    "NETWORK": ("n.call_function", "n.helper.port_ref", "n.url.ftp", "n.url.sftp", "n.url.http", "n.helper.port",
        "n.lent.port"),
    "FILESYSTEM": ("f.get_local_file", "f.url.file", "f.url.file.var", "f.url.file.default_path", "f.sftp.key",
        "f.helper.local", "f.lent.local", "f.tmp_location", "f.helper.tmp", "f.helper.tmp_capability", "f.lent.tmp",
        "f.placeholder", "x.normalize_dir"),
    "EXTERNAL_INFO": ("e.substitute", "e.tmp_location", "e.own_env", "x.normalize_dir"),
    "EMBEDDED_LOGIC": ("l.eval", "l.eval.hash", "l.eval.yaml", "l.helper.eval", "l.lent.eval", "l.str", "l.plain"),
};

#! the members that declare NETWORK: code restricted from the network cannot reference them
const NetworkParse = {
    "get_free_port": "Util::get_free_port();",
    "get_file_from_ftp": "Util::get_file_from_ftp(\"ftp://127.0.0.1:1\", \"/x\");",
    "get_file_from_sftp": "Util::get_file_from_sftp(\"sftp://127.0.0.1:1\", \"/x\");",
    "get_file_from_http": "Util::get_file_from_http(\"http://127.0.0.1:1\");",
};

#! the checks that an unrestricted Program runs after the restricted ones
const UnrestrictedChecks = ("f.get_local_file", "l.eval", "n.helper.port", "e.tmp_location", "e.substitute",
    "x.normalize_dir");

string mode = ARGV[0];
string restriction = ARGV[1];
string order = ARGV[2];
string dir = ARGV[3];
int closed_port = ARGV[4].toInt();
int po = Restrictions{restriction};

list<string> out = ();

Program sub make(int po, string label, string code = "") {
    Program p(PO_NEW_STYLE | po);
    p.setExecMode(Modes{mode});
    p.parse(Header + code, label);
    return p;
}

# a minimal HTTP server for the one request of the check of the REFLECTION restriction, in a thread of its own
*Socket http_listener;
int http_port = 0;
Counter http_done();
if (po == PO_NO_REFLECTION) {
    http_listener = new Socket();
    if (http_listener.bind("127.0.0.1:0")) {
        throw "Q6954-ERROR", "cannot bind";
    }
    http_listener.listen();
    http_port = http_listener.getSocketInfo().port;
    http_done.inc();
    background sub () {
        on_exit http_done.dec();
        try {
            Socket s = http_listener.accept(-1);
            string req;
            while (req !~ /\r\n\r\n/) {
                req += s.recv(-1, 60s);
            }
            s.send("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 4\r\nConnection: close\r\n\r\n"
                "body");
            s.close();
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("HTTP server: %s: %s\n", ex.err, ex.desc);
        }
    }();
}

if (order == "unrestricted-first") {
    load_module("Util");
    load_module("Q6954UtilHelper");
}

# the first load of the restricted Program
try {
    make(po, "load");
    push out, "load=loaded";
} catch (hash<ExceptionInfo> ex) {
    push out, "load=" + ex.err;
}

if (order == "restricted-first") {
    load_module("Util");
    load_module("Q6954UtilHelper");
}

object reader = create_object("Q6954UtilHelper::Reader");
hash<auto> args = {
    "port": closed_port,
    "http_port": http_port,
    "file": dir + "/f.txt",
    "dir": dir,
    "reader": reader,
};

if (out[0] == "load=loaded") {
    if (po & PO_NO_NETWORK) {
        foreach hash<auto> i in (NetworkParse.pairIterator()) {
            try {
                make(po, "parse " + i.key, "sub f() { " + i.value + " }");
                push out, "n.parse." + i.key + "=parsed";
            } catch (hash<ExceptionInfo> ex) {
                push out, sprintf("n.parse.%s=%s:%s", i.key, ex.err, ex.desc =~ /\bNETWORK\b/ ? "NETWORK" : ex.desc);
            }
        }
    }
    Program p = make(po, "checks", Checks);
    hash<string, bool> done;
    foreach hash<auto> i in (DomainChecks.pairIterator()) {
        if (!(po & Restrictions{i.key})) {
            continue;
        }
        foreach string c in (i.value) {
            if (done{c}) {
                continue;
            }
            done{c} = True;
            push out, c + "=" + p.callFunction("t", c, args);
        }
    }
    if (po & PO_NO_FILESYSTEM) {
        # the temporary directory that the host set for the restricted Program is given to it
        Program t = make(po, "program temp dir", Checks);
        t.setTempDir(dir);
        push out, "f.tmp_location.program_dir=" + t.callFunction("t", "f.tmp_location", args);
    }
    if (po == PO_NO_REFLECTION) {
        push out, "r.http=" + p.callFunction("t", "r.http", args);
    }
}

# an unrestricted Program after the restricted one: Util gives it the host's data and capabilities
Program u = make(0, "unrestricted", Checks);
foreach string c in (UnrestrictedChecks) {
    push out, "u." + c + "=" + u.callFunction("t", c, args);
}

# no check loaded the ssh2 module: the key files of the caller were refused before
push out, "ssh2=" + (exists get_module_hash().ssh2 ? "loaded" : "not loaded");
# the Util module that the Programs use
push out, "util=" + (get_module_hash().Util.filename =~ /\.qmod$/ ? "qmod" : "source");

if (http_listener) {
    # the request of the check was answered, or the server is woken by a connection that sends nothing
    if (http_done.getCount()) {
        Socket wake();
        wake.connect("127.0.0.1:" + http_port);
        wake.close();
    }
    http_done.waitForZero();
    http_listener.close();
}
printf("%s\n", out.join("\n"));
