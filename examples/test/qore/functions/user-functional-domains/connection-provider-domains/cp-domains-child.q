#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of ConnectionProviderDomains-<n>.qtest: Programs with the given restrictions, one of them with a
# SandboxManager, use the members of ConnectionProvider that check a functional domain, after a restricted Program,
# the sandboxed one or the host loaded ConnectionProvider first (qore#6954)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode> <restriction> <order: restricted-first | sandboxed-first | unrestricted-first> <closed port>
# prints one "<program>.<check>=<result>" line per check; the checks of a domain run only if the restriction
# restricts it; <program> is "p" for the restricted Program, "s" for the sandboxed one and "u" for an unrestricted one

%modern
%no-child-restrictions

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the restrictions of the cases
const Restrictions = {
    "NETWORK": PO_NO_NETWORK,
    "FILESYSTEM": PO_NO_FILESYSTEM,
    "EXTERNAL_INFO": PO_NO_EXTERNAL_INFO,
    "THREAD_INFO": PO_NO_THREAD_INFO,
    "EMBEDDED_LOGIC": PO_NO_EMBEDDED_LOGIC,
    "REFLECTION": PO_NO_REFLECTION,
    "THREAD_CLASS": PO_NO_THREAD_CLASSES,
    "ALL": PO_NO_NETWORK | PO_NO_FILESYSTEM | PO_NO_EXTERNAL_INFO | PO_NO_THREAD_INFO | PO_NO_EMBEDDED_LOGIC
        | PO_NO_REFLECTION | PO_NO_THREAD_CLASSES | PO_NO_PROCESS_CONTROL | PO_NO_THREAD_CONTROL,
    "LOCKDOWN": PO_LOCKDOWN & ~PO_NO_MODULES,
    # the parse options of a sandboxed Qorus interface
    "QORUS": (PO_LOCKDOWN & ~(PO_NO_MODULES | PO_NO_THREAD_CLASSES)) | PO_NO_UNCONTROLLED_APIS,
    "MODULES": PO_NO_MODULES,
};

const Header = "%modern\n%requires ConnectionProvider\n%requires Q6954CpHelper\n";

#! the run-time checks: each returns the result of a call with the argument hash given
const Checks = "
string sub show(auto v) {
    switch (v.typeCode()) {
        case NT_OBJECT: return v.className();
        case NT_LIST: return v.join(\",\");
    }
    return sprintf(\"%s\", v);
}

string sub attempt(code c) {
    try {
        return show(c());
    } catch (hash<ExceptionInfo> ex) {
        # the refusal of AbstractConnection::checkCallerClientDomains() is told apart from the other refusals
        if (ex.err == \"PERMISSION-DENIED\"
            && ex.desc =~ /may use only a connection that unrestricted code created and lent to it/) {
            return ex.err + \" (not lent)\";
        }
        return ex.err;
    }
}

string sub pingStatus(object c) {
    string status = c.status;
    *bool up = c.up;
    try {
        c.ping(PF_THROW_EXCEPTION);
    } catch (hash<ExceptionInfo> ex) {
    }
    return (c.status == status && c.up === up) ? \"unchanged\" : sprintf(\"changed: %y\", c.status);
}

string sub t(string c, hash<auto> a) {
    switch (c) {
        case \"n.http.get\": return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").get(False); });
        case \"n.ftp.get\": return attempt(auto sub () { return Q6954CpHelper::conn(\"ftp\").get(False); });
        case \"n.http.poll\": return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").getPollImpl(); });
        case \"n.http.startpoll\":
            return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").startPollConnect(); });
        case \"n.http.ping\": return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").ping(); });
        case \"n.http.ping.status\": return pingStatus(Q6954CpHelper::conn(\"http\"));
        case \"n.helper.get\": return attempt(auto sub () { return Q6954CpHelper::getFor(\"http\"); });
        case \"n.call_method\":
            return attempt(auto sub () { return call_object_method(Q6954CpHelper::conn(\"http\"), \"get\", False); });
        case \"n.http.async\": return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").getAsync(False); });
        case \"n.ftp.async\": return attempt(auto sub () { return Q6954CpHelper::conn(\"ftp\").getAsync(False); });
        case \"n.http.dp\": return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").getDataProvider(); });
        case \"n.http.dp.subtype\":
            return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").getDataProvider(\"http\"); });
        case \"n.http.pollreq\":
            return attempt(auto sub () {
                return Q6954CpHelper::conn(\"http\").startPollRequest(\"GET\", \"/\", NOTHING);
            });
        case \"n.init.lib.get\":
            return attempt(auto sub () { return Q6954CpHelper::use(Q6954CpHelper::conn(\"http\")); });
        # a connection that the host created and gave to library code, which holds it and uses it for its callers
        case \"n.held.get\": return attempt(auto sub () { return Q6954CpHelper::held(\"get\"); });
        case \"n.held.async\": return attempt(auto sub () { return Q6954CpHelper::held(\"async\"); });
        case \"n.held.dp\": return attempt(auto sub () { return Q6954CpHelper::held(\"dp\"); });
        case \"n.held.ping\": return attempt(auto sub () { return Q6954CpHelper::held(\"ping\"); });
        case \"n.held.poll\": return attempt(auto sub () { return Q6954CpHelper::held(\"poll\"); });
        case \"n.held.pollreq\": return attempt(auto sub () { return Q6954CpHelper::held(\"pollreq\"); });
        case \"n.lent.http.get\": return attempt(auto sub () { return a.http.get(False); });
        case \"n.lent.http.async\": return attempt(auto sub () { return a.http.getAsync(False); });
        case \"n.lent.http.dp\": return attempt(auto sub () { return a.http.getDataProvider(); });
        case \"n.lent.lib.get\": return attempt(auto sub () { return Q6954CpHelper::use(a.http); });
        case \"n.copy.lib.get\": return attempt(auto sub () { return Q6954CpHelper::use(a.http.copy()); });
        case \"n.lent.ftp.get\": return attempt(auto sub () { return a.ftp.get(False); });
        case \"n.lent.http.startpoll\": return attempt(auto sub () { return a.http.startPollConnect(); });
        case \"n.new.http\":
            return attempt(auto sub () { return new HttpConnection(\"x\", \"x\", \"http://127.0.0.1:\" + a.port); });
        case \"f.fs.get\": return attempt(auto sub () { return Q6954CpHelper::conn(\"fs\").get(False); });
        case \"f.fs.poll\": return attempt(auto sub () { return Q6954CpHelper::conn(\"fs\").getPollImpl(); });
        case \"f.fs.ping\": return attempt(auto sub () { return Q6954CpHelper::conn(\"fs\").ping(); });
        case \"f.fs.ping.status\": return pingStatus(Q6954CpHelper::conn(\"fs\"));
        case \"f.helper.get\": return attempt(auto sub () { return Q6954CpHelper::getFor(\"fs\"); });
        case \"f.lent.fs.get\": return attempt(auto sub () { return a.fs.get(False); });
        case \"f.lent.lib.get\": return attempt(auto sub () { return Q6954CpHelper::use(a.fs); });
        case \"f.lent.fs.dp\": return attempt(auto sub () { return a.fs.getDataProvider(); });
        case \"f.lent.fs.dp.filepoller\":
            return attempt(auto sub () { return a.fs.getDataProvider(\"filepoller\"); });
        case \"n.lent.ftp.dp.ftppoller\":
            return attempt(auto sub () { return a.ftp.getDataProvider(\"ftppoller\"); });
        case \"f.new.fs\": return attempt(auto sub () { return new FilesystemConnection(\"x\", \"x\", \"file:///\"); });
        case \"f.fs.dp\": return attempt(auto sub () { return Q6954CpHelper::conn(\"fs\").getDataProvider(); });
        case \"f.fs.dp.filepoller\":
            return attempt(auto sub () { return Q6954CpHelper::conn(\"fs\").getDataProvider(\"filepoller\"); });
        case \"n.ftp.dp.ftppoller\":
            return attempt(auto sub () { return Q6954CpHelper::conn(\"ftp\").getDataProvider(\"ftppoller\"); });
        case \"r.scheme\":
            return attempt(auto sub () { return Q6954CpHelper::conn(\"http\").getConnectionSchemeInfo().display_name; });
        case \"r.cls\": return attempt(auto sub () {
            auto cls = Q6954CpHelper::conn(\"http\").getConnectionSchemeInfo().cls;
            return cls.getName();
        });
        case \"r.subtypes\":
            return attempt(auto sub () { return keys Q6954CpHelper::conn(\"fs\").getDataProviderSubtypes(); });
        case \"c.new.fs\": return attempt(auto sub () { return new FilesystemConnection(\"x\", \"x\", \"file:///\"); });
        case \"c.monitor\": return attempt(auto sub () {
            PollingConnectionMonitor m();
            m.setAutostart(False);
            m.add(Q6954CpHelper::conn(\"http\"));
            return m.getInfo().connections.size();
        });
        case \"x.provider.url\":
            # live-provider-optin: Q6954CpProvider.qm defines it (127.0.0.1:1, no credentials)
            return attempt(auto sub () { return get_connection(\"q6954-provider-http\").getSafeUrl(); });
        case \"x.provider.get\":
            # live-provider-optin: Q6954CpProvider.qm defines it (127.0.0.1:1, no credentials)
            return attempt(auto sub () { return get_connection(\"q6954-provider-http\").get(False); });
    }
    throw \"Q6954-ERROR\", c;
}
";

#! the checks of each functional domain that run if the restriction restricts it
const DomainChecks = {
    "NETWORK": ("n.http.get", "n.ftp.get", "n.http.poll", "n.http.startpoll", "n.http.ping", "n.http.ping.status",
        "n.helper.get", "n.call_method", "n.http.async", "n.ftp.async", "n.http.dp", "n.http.dp.subtype",
        "n.http.pollreq", "n.init.lib.get", "n.lent.http.get", "n.lent.ftp.get", "n.lent.http.startpoll",
        "n.lent.http.async", "n.lent.http.dp", "n.lent.lib.get", "n.copy.lib.get", "n.new.http", "n.held.get",
        "n.held.async", "n.held.dp", "n.held.ping", "n.held.poll", "n.held.pollreq", "n.ftp.dp.ftppoller",
        "n.lent.ftp.dp.ftppoller"),
    "FILESYSTEM": ("f.fs.get", "f.fs.poll", "f.fs.ping", "f.fs.ping.status", "f.helper.get", "f.lent.fs.get",
        "f.lent.lib.get", "f.new.fs", "f.fs.dp", "f.fs.dp.filepoller",
        "f.lent.fs.dp", "f.lent.fs.dp.filepoller"),
    "REFLECTION": ("r.scheme", "r.cls", "r.subtypes"),
    "THREAD_CLASS": ("c.new.fs", "c.monitor"),
    "EXTERNAL_INFO": ("x.provider.url", "x.provider.get"),
    "THREAD_INFO": ("x.provider.url", "x.provider.get"),
    "EMBEDDED_LOGIC": ("x.provider.url", "x.provider.get"),
};

#! the domain options of the checks
const DomainOptions = {
    "NETWORK": PO_NO_NETWORK,
    "FILESYSTEM": PO_NO_FILESYSTEM,
    "REFLECTION": PO_NO_REFLECTION,
    "THREAD_CLASS": PO_NO_THREAD_CLASSES,
    "EXTERNAL_INFO": PO_NO_EXTERNAL_INFO,
    "THREAD_INFO": PO_NO_THREAD_INFO,
    "EMBEDDED_LOGIC": PO_NO_EMBEDDED_LOGIC,
};

#! the checks that an unrestricted Program runs after the restricted ones
const UnrestrictedChecks = ("n.http.get", "n.helper.get", "n.http.startpoll", "n.http.async", "n.http.dp",
    "n.http.pollreq", "n.lent.lib.get", "n.held.get", "n.held.async", "f.fs.get", "f.fs.dp", "f.fs.dp.filepoller",
    "n.ftp.dp.ftppoller", "r.subtypes", "x.provider.get");

string mode = ARGV[0];
string restriction = ARGV[1];
string order = ARGV[2];
int closed_port = ARGV[3].toInt();
int po = Restrictions{restriction};

list<string> out = ();

Program sub make(int po, bool sandbox, string label, string code = "") {
    Program p(PO_NEW_STYLE | po);
    if (sandbox) {
        SandboxManager mgr();
        p.setSandboxManager(mgr);
    }
    p.setExecMode(Modes{mode});
    p.parse(Header + code, label);
    return p;
}

if (order == "unrestricted-first") {
    load_module("ConnectionProvider");
    load_module("Q6954CpHelper");
}

# the first loads of the restricted Programs, in the order given
hash<string, string> loaded;
foreach string prog in (order == "sandboxed-first" ? ("s", "p") : ("p", "s")) {
    try {
        make(po, prog == "s", "load");
        loaded{prog} = "loaded";
    } catch (hash<ExceptionInfo> ex) {
        loaded{prog} = ex.err;
    }
}
out += ("p.load=" + loaded.p, "s.load=" + loaded.s);

if (order != "unrestricted-first") {
    load_module("ConnectionProvider");
    load_module("Q6954CpHelper");
}

# the connections that the host creates and lends to the restricted Programs
hash<auto> args = {
    "port": closed_port,
    "http": create_object("ConnectionProvider::HttpConnection", "lent-http", "test",
        "http://127.0.0.1:" + closed_port),
    "ftp": create_object("ConnectionProvider::FtpConnection", "lent-ftp", "test", "ftp://127.0.0.1:" + closed_port),
    "fs": create_object("ConnectionProvider::FilesystemConnection", "lent-fs", "test", "file:///"),
};
# a connection that the host creates and gives to library code, which holds it privately and uses it for its callers
call_function("Q6954CpHelper::hold", create_object("ConnectionProvider::HttpConnection", "held-http", "test",
    "http://127.0.0.1:" + closed_port));

foreach string prog in (("p", "s")) {
    if (loaded{prog} != "loaded") {
        continue;
    }
    Program p = make(po, prog == "s", "checks", Checks);
    hash<string, bool> done;
    foreach hash<auto> i in (DomainChecks.pairIterator()) {
        if (!(po & DomainOptions{i.key})) {
            continue;
        }
        foreach string c in (i.value) {
            if (done{c}) {
                continue;
            }
            done{c} = True;
            push out, prog + "." + c + "=" + p.callFunction("t", c, args);
        }
    }
}

# an unrestricted Program after the restricted ones: the module gives it the clients of its connections
Program u = make(0, False, "unrestricted", Checks);
foreach string c in (UnrestrictedChecks) {
    push out, "u." + c + "=" + u.callFunction("t", c, args);
}

# the ConnectionProvider module that the Programs use
push out, "cp=" + (get_module_hash().ConnectionProvider.filename =~ /\.qmod$/ ? "qmod" : "source");
printf("%s\n", out.join("\n"));
