#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code of a host Program lent to code restricted from external information answers as the borrower would also in
# the threads that it starts during the lent call and in every check of the external-information domain (qore#7693):
# - a thread that the host code starts during the lent call (the background operator, a nested thread, a ThreadPool
#   task) answers as the borrower; a thread that the host started before the call and gives work to during it
#   answers for the host (the host's own code acting on its choice)
# - the generic check of the caller's domain (SandboxManager::isCallerRestricted()), a user function that declares
#   the domain, and the module information (get_module_hash(), get_module_list())
# The host's own calls are unchanged.  Every execution mode and qcc executable must print the expected output (see
# lent-program-threads.qtest)
#
# usage: lent-program-threads.q <scratch directory> <execution mode of the Programs: ast|ir|jit|tiered>

%modern
%no-child-restrictions

%requires Util

string scratch = ARGV[0];

#! the execution modes of the Programs that the worker creates, which do not take the process's
const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};
ExecMode mode = Modes{ARGV[1] ?? "ast"};
string dir = scratch + "/host";
mkdir(dir);

#! the host Program: its functions answer the requests of information in the thread that runs them and in threads
#! that they start
Program host(PO_NEW_STYLE);
host.setExecMode(mode);
host.setTempDir(dir);
host.loadModule("Util");
host.loadModule(get_script_dir() + "/mods/LentDomain.qm");
host.parse("%modern
%requires LentDomain

#! the answers of the requests of information in the calling thread
string sub info() {
    string pid;
    try {
        pid = getpid() > 0 ? 'pid' : 'none';
    } catch (hash<ExceptionInfo> ex) {
        pid = ex.err;
    }
    string tmp = tmp_location() == '" + dir + "' ? 'host dir' : 'not host dir';
    string domain;
    try {
        domain = LentDomain::info();
    } catch (hash<ExceptionInfo> ex) {
        domain = ex.err;
    }
    bool restricted = SandboxManager::isCallerRestricted(DOM_EXTERNAL_INFO);
    hash<auto> mh = get_module_hash();
    bool mhfile = exists mh.LentDomain.filename;
    bool mlfile = exists (select get_module_list(), \$1.name == 'LentDomain')[0].filename;
    return sprintf('pid=%s tmp=%s domain=%s restricted=%y modhash-file=%y modlist-file=%y', pid, tmp, domain,
        restricted, mhfile, mlfile);
}

#! the answers in a thread that the host code starts
string sub bg() {
    Queue q();
    background q.push(info());
    return q.get();
}

#! the answers in a thread started by a thread that the host code starts
string sub nested() {
    Queue q();
    background (sub () { Queue q2(); background q2.push(info()); q.push(q2.get()); })();
    return q.get();
}

#! the answers in a task of a ThreadPool that the host code submits to
string sub pool() {
    ThreadPool tp(1);
    Queue q();
    tp.submit(sub () { q.push(info()); });
    string rv = q.get();
    tp.stopWait();
    return rv;
}

#! a worker thread that the host starts before the lent calls, and that runs the work that it is given
our Queue req;
our Queue resp;
sub start_worker() {
    req = new Queue();
    resp = new Queue();
    background (sub () {
        while (True) {
            auto c = req.get();
            if (!c) {
                break;
            }
            resp.push(c());
        }
    })();
}
sub stop_worker() {
    req.push(NOTHING);
}
string sub via_worker() {
    req.push(\\info());
    return resp.get();
}

#! a poll operation that the host code submits: its continuePoll() runs on a worker of the async I/O controller
class Op inherits AbstractPollOperation {
    public {
        *string seen;
        bool done = False;
    }
    string getGoal() { return 'done'; }
    string getState() { return done ? 'done' : 'started'; }
    bool goalReached() { return done; }
    *hash<SocketPollInfo> continuePoll() {
        seen = info();
        done = True;
    }
}

#! the answers in a step of a poll operation that the host code submits
string sub op() {
    Socket s();
    Op o();
    *Queue q = AsyncIoController::submit(<SocketPollOperationInfo>{'sock': s, 'spop': o, 'owner': 'lent-test'});
    if (q) {
        q.get(30s);
    }
    return o.seen ?? 'not run';
}

#! a class of the host Program, whose methods answer as info() does
class C {
    string m() { return info(); }
}

#! a serializable class of the host Program; its deserialization code records what info() answers there
our *string g_deser_info;
class SC inherits Serializable {
    public {
        int v = 1;
    }
    string m() { return info(); }
    private:internal deserializeMembers(hash<auto> members) {
        v = members.v;
        g_deser_info = info();
    }
}
our binary g_sc_data = Serializable::serialize(new SC());
our binary g_plain_data = Serializable::serialize({'a': 1});
our LentDomain::Ser g_ser();

#! an object of a module, created when it is first needed and kept for the host's later calls
our *LentDomain::Obj g_lazy;
string sub lazy() {
    if (!g_lazy) {
        g_lazy = new LentDomain::Obj();
    }
    return sprintf('restricted=%y', g_lazy.restricted());
}

#! thread initialization code that the host code sets: it runs at the first entry of every new thread
our *string g_init_out;
sub set_init() {
    set_thread_init(sub () { g_init_out = info(); });
}
string sub init_out() {
    Queue q();
    background q.push(True);
    q.get();
    return g_init_out ?? 'not run';
}

#! a value nested deeply, without code
our list<auto> g_deep;
sub make_deep(int n) {
    list<auto> l = ();
    for (int i = 0; i < n; ++i) {
        l = (l,);
    }
    g_deep = l;
}

#! a global variable that the borrower sets
our auto g_set;

#! a builtin object shared through a global variable, and a lent call reference that the host stored
our Queue g_q();
our auto g_lent_ref;

#! a Queue and an object of a module class holding code of the host: containers that the scan looks into
our Queue g_qcode();
g_qcode.push(\\info());
our LentDomain::Obj g_mobj();
g_mobj.c = \\info();
our LentDomain::ModQueue g_mq();
g_mq.push(\\info());

#! global variables with code and with data, which the borrower fetches by name
our C g_obj = new C();
our list<auto> g_objl = (new C(),);
our code g_closure = string sub () { return info(); };
our code g_ref = \\info();
our hash<auto> g_hash = {'c': \\info()};
our int g_int = 1;
", "host");
# the initializations of its global variables
host.run();
# a call reference that the Program object gives is called as a lent call
host.setGlobalVarValue("g_lent_ref", host.getCallReference("info"));
# parse defines with code of the host and with data
host.define("CB", host.getGlobalVariable("g_closure"));
host.define("DATA", 1);
host.callFunction("start_worker");

#! a host Program that allows weak references: a weak reference to a hash with code in a global variable
Program whost(PO_NEW_STYLE | PO_ALLOW_WEAK_REFERENCES);
whost.setExecMode(mode);
whost.parse("%modern
string sub info2() { return 'host code'; }
our hash<auto> g_target = {'c': \\info2()};
our hash<auto> g = {};
g.w := g_target;
", "whost");
whost.run();

#! a host Program that is restricted from external information itself: its code answers for itself as restricted, so
#! its code values may be fetched
Program rhost(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
rhost.setExecMode(mode);
rhost.parse("%modern
our code g_closure = string sub () { return 'restricted host code'; };
class RS inherits Serializable {
    public {
        int v = 2;
    }
}
our binary g_rs_data = Serializable::serialize(new RS());
", "rhost");
rhost.run();

#! the borrower: code restricted from external information, which calls the host's functions
Program borrower(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
borrower.setExecMode(mode);
borrower.parse("%modern
our *code g_hostcode;
auto sub call(Program h, string f) {
    try {
        return h.callFunction(f);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub fetch(Program h, string v) {
    try {
        auto rv = h.getGlobalVariable(v);
        return rv.typeCode() == NT_INT ? sprintf('%d', rv) : rv.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub expr(Program h, string src) {
    try {
        Expression e(h, src, 'expr');
        auto rv = e.eval();
        return rv.typeCode() == NT_INT ? sprintf('%d', rv) : rv.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub side(Program h) {
    # the borrower's own container in a global of the host, which an expression of the host's code would fill
    Queue q();
    h.setGlobalVarValue('g_set', q);
    try {
        Expression e(h, 'g_set.push(string sub () { return info(); })', 'side');
        e.eval();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return q.size() ? 'host code in its container' : 'none';
}
string sub parse_into(Program h) {
    try {
        h.parsePending('int sub mk_borrowed() { return 1; }', 'borrowed');
        return 'parsed';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub load_into(Program h, string path) {
    try {
        h.loadModule(path);
        return 'loaded';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub deser(Program h, string var) {
    try {
        return h.deserialize(h.getGlobalVariable(var)).type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub get_define(Program h, string name) {
    try {
        auto v = h.getDefine(name);
        return v.typeCode() == NT_INT ? sprintf('%d', v) : v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub own_fetch(Program self) {
    # the borrower's own Program: its values are its own, also code of the host that it holds
    return self.getGlobalVariable('g_hostcode').type();
}
string sub parse_own() {
    # a Program that the borrower creates is restricted as the borrower is: it parses its code
    Program p(PO_NEW_STYLE);
    p.parse('int sub f() { return 7; }', 'own');
    return sprintf('f() = %d', p.callFunction('f'));
}
string sub set_own(Program h) {
    h.setGlobalVarValue('g_set', string sub () { return 'borrower code'; });
    return fetch(h, 'g_set');
}
string sub fetch_all(Program h) {
    try {
        return sprintf('%d keys', h.getGlobalVars().size());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
", "borrower");

host.callFunction("make_deep", 300000);
foreach string f in (("info", "bg", "nested", "pool", "op", "via_worker")) {
    printf("borrower %s: %s\n", f, borrower.callFunction("call", host, f));
}
foreach string f in (("info", "bg", "nested", "pool", "op")) {
    printf("host %s: %s\n", f, host.callFunction(f));
}
# code values fetched by name
foreach string v in (("g_closure", "g_ref", "g_hash", "g_int")) {
    printf("borrower fetches %s: %s\n", v, borrower.callFunction("fetch", host, v));
}
foreach string v in (("g_obj", "g_objl", "g_deep", "g_q", "g_lent_ref", "g_qcode", "g_mobj", "g_mq")) {
    printf("borrower fetches %s: %s\n", v, borrower.callFunction("fetch", host, v));
}
printf("borrower fetches a weak reference to a hash with code: %s\n", borrower.callFunction("fetch", whost, "g"));
printf("borrower fetches its own closure stored in the host: %s\n", borrower.callFunction("set_own", host));
printf("borrower evaluates an expression giving a closure: %s\n", borrower.callFunction("expr", host,
    "string sub () { return info(); }"));
printf("borrower evaluates an expression giving data: %s\n", borrower.callFunction("expr", host, "1 + 1"));
printf("borrower evaluates an expression that fills its own container: %s\n", borrower.callFunction("side", host));
printf("borrower parses code into the host: %s\n", borrower.callFunction("parse_into", host));
printf("borrower parses code into a Program of its own: %s\n", borrower.callFunction("parse_own"));
printf("borrower deserializes an object of a host class: %s\n", borrower.callFunction("deser", host, "g_sc_data"));
# the object of the host's class is refused when it is made in the lent call (qore#8690), so its deserialization code
# does not run
printf("host deserialization code in the borrower's call: %s\n", host.getGlobalVariable("g_deser_info") ?? "not run");
printf("borrower deserializes data: %s\n", borrower.callFunction("deser", host, "g_plain_data"));
printf("borrower deserializes an object of a restricted host's class: %s\n", borrower.callFunction("deser", rhost,
    "g_rs_data"));
printf("borrower fetches a serializable module object with data: %s\n", borrower.callFunction("fetch", host, "g_ser"));
borrower.setGlobalVarValue("g_hostcode", host.getGlobalVariable("g_closure"));
printf("borrower fetches host code from its own Program: %s\n", borrower.callFunction("own_fetch", borrower));
printf("borrower gets a parse define with host code: %s\n", borrower.callFunction("get_define", host, "CB"));
printf("borrower gets a parse define with data: %s\n", borrower.callFunction("get_define", host, "DATA"));
printf("borrower loads a module into the host: %s\n", borrower.callFunction("load_into", host,
    get_script_dir() + "/mods/LentLoad.qm"));
# objects created and callbacks registered during a lent call are the host's afterwards
printf("borrower lazy: %s\n", borrower.callFunction("call", host, "lazy"));
printf("host lazy: %s\n", host.callFunction("lazy"));
borrower.callFunction("call", host, "set_init");
printf("host thread init set in a lent call: %s\n", host.callFunction("init_out"));
printf("borrower fetches all: %s\n", borrower.callFunction("fetch_all", host) =~ /keys$/ ? "keys" : borrower.callFunction("fetch_all", host));
printf("borrower fetches g_closure of a restricted host: %s\n", borrower.callFunction("fetch", rhost, "g_closure"));
foreach string v in (("g_closure", "g_ref", "g_hash", "g_int")) {
    auto val = host.getGlobalVariable(v);
    printf("host fetches %s: %s\n", v, val.typeCode() == NT_INT ? sprintf("%d", val) : val.type());
}
host.callFunction("stop_worker");
host.waitForThreads();
