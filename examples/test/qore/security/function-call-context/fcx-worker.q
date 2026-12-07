#!/usr/bin/env qore
# the call Program context of the body of a function and of a closure (qore#7394): run by ../function-call-context.qtest
# Each line is "<case>: <result>"; the frames are named by their Program: host (this script), T (a child Program), TS
# (a sandboxed child Program), TR (a child Program restricted from process control, databases and terminal I/O) and M
# (the library module FcxLib)

%modern
%no-child-restrictions
%requires FcxLib
%requires YamlTagHandler
%requires AsyncSocketIo
%requires Logger

#! the code of the child Programs
const ChildCode = "%modern
%requires FcxLib
list<string> sub g() { return FcxLib::Lib::frames(); }
list<string> sub g1() { return g(); }
list<string> sub gs() { return TS::s(); }
class TS {
    static list<string> s() { return FcxLib::Lib::frames(); }
    list<string> m() { return FcxLib::Lib::frames(); }
}
*code sub mk(string shape) {
    switch (shape) {
        case \"function\": return list<string> sub () { return g(); };
        case \"static\": return list<string> sub () { return TS::s(); };
        case \"module\": return list<string> sub () { return FcxLib::Lib::frames(); };
        case \"method\": return list<string> sub () { TS o(); return o.m(); };
        case \"function-chain\": return list<string> sub () { return g1(); };
        case \"function-static\": return list<string> sub () { return gs(); };
        case \"module-function\": return list<string> sub () { return FcxLib::libs(); };
    }
}
string sub check_register() { return FcxLib::libregister(); }
string sub check_direct() { return FcxLib::libcheck(); }
string sub check_static() { return FcxLib::libcheck_static(); }
string sub check_method() { return FcxLib::Lib::checks(); }
code sub mk_check(string which) {
    switch (which) {
        case \"direct\": return string sub () { return FcxLib::libcheck(); };
        case \"static\": return string sub () { return FcxLib::libcheck_static(); };
        case \"register\": return string sub () { return FcxLib::libregister(); };
    }
    return string sub () { return FcxLib::Lib::checks(); };
}
# the host's code, called by this Program's code through a function of the library module
auto sub call_host(code c) { return FcxLib::libcall(c); }
auto sub call_direct(code c) { return c(); }
";

const Shapes = ("function", "static", "module", "method", "function-chain", "function-static", "module-function");

Program t(PO_NEW_STYLE);
t.parse(ChildCode, "T");
Program ts(PO_NEW_STYLE);
ts.setSandboxManager(new SandboxManager());
ts.parse(ChildCode, "TS");
Program tr(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL | PO_NO_DATABASE | PO_NO_TERMINAL_IO);
tr.parse(ChildCode, "TR");

hash<string, string> names = {
    FcxLib::Lib::callerId().toString(): "host",
    t.getProgramId().toString(): "T",
    ts.getProgramId().toString(): "TS",
    tr.getProgramId().toString(): "TR",
    FcxLib::Lib::ownId().toString(): "M",
};

string sub fmt(list<string> l) {
    list<string> out = ();
    foreach string f in (l) {
        (*string fn, *string id) = (f =~ x/^(.*)=(-?[0-9]+)$/);
        out += sprintf("%s:%s", fn, names{id} ?? "other");
    }
    return out.join(" ");
}

class HostCls {
    static auto run(code c) { return c(); }
}

# 1) the frames of the calls that the code of a closure of T makes, when the host calls the closure; and after the calls
# have run many times, which runs them on other paths (the IR fast paths and native code)
foreach string shape in (Shapes) {
    code c = t.callFunction("mk", shape);
    auto cold = HostCls::run(c);
    auto warm;
    for (int i = 0; i < 3000; ++i) {
        warm = HostCls::run(c);
    }
    printf("closure-%s: %s\n", shape, fmt(cold));
    printf("closure-%s-warm: %s\n", shape, fmt(warm));
}
# a plain function of the library called by the host
printf("host-module-function: %s\n", fmt(FcxLib::libs()));
# a function of T called through Program::callFunction()
printf("call-function: %s\n", fmt(t.callFunction("g1")));

# 2) what library code sees of the code that calls it: the sandboxed Program TS and the restricted Program TR call
# a plain function of the library whose body makes the checks, one that makes them through a static method of the
# library, and the static method itself; directly, from a closure that the host calls, and when the library calls
# code of the host for them
foreach hash<auto> i in ({"TS": ts, "TR": tr}.pairIterator()) {
    Program p = i.value;
    foreach string which in (("direct", "static", "method", "register")) {
        printf("%s-%s: %s\n", i.key, which, p.callFunction("check_" + which));
        code c = p.callFunction("mk_check", which);
        auto cold = HostCls::run(c);
        auto warm;
        for (int j = 0; j < 3000; ++j) {
            warm = HostCls::run(c);
        }
        printf("%s-%s-closure: %s\n", i.key, which, cold);
        printf("%s-%s-closure-warm: %s\n", i.key, which, warm);
    }
    # the host's code that this Program's code calls, through a function of the library and directly
    code host_check = string sub () { return FcxLib::libcheck(); };
    printf("%s-host-code-via-library: %s\n", i.key, p.callFunction("call_host", host_check));
    printf("%s-host-code: %s\n", i.key, p.callFunction("call_direct", host_check));
    # the process-control capability that a frame check of a library method sees when the host's code calls it for
    # this Program: the host's code makes the call
    code host_mask = string sub () { return FcxLib::Lib::callerMask(); };
    printf("%s-host-code-mask: %s\n", i.key, p.callFunction("call_direct", host_mask));
}

# 3) the plain functions of the standard modules that check the code that calls them, called by the sandboxed and the
# restricted Program
const LibraryChecks = "%modern
%requires YamlTagHandler
%requires AsyncSocketIo
%requires Logger
string sub yaml_handlers() { return sprintf(\"%y\", YamlTagHandler::get_yaml_tag_handlers()); }
string sub yaml_registry() {
    try {
        YamlTagHandler::globalTagRegistry();
        return \"granted\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# the logger that the host set on the process-wide async I/O controller wrapper, which the wrapper hides from code
# that is sandboxed or acts for sandboxed code (qore#8816: every caller gets the same wrapper)
our *Logger async_logger;
sub set_async_logger(Logger l) {
    async_logger = l;
}
string sub async_controller() {
    return AsyncSocketIo::getGlobalAsyncIoController().isLogger(async_logger) ? \"logger\" : \"no logger\";
}
code sub mk(string which) {
    switch (which) {
        case \"yaml-handlers\": return string sub () { return yaml_handlers(); };
        case \"yaml-registry\": return string sub () { return yaml_registry(); };
    }
    return string sub () { return async_controller(); };
}
";
Program lts(PO_NEW_STYLE);
lts.setSandboxManager(new SandboxManager());
lts.parse(LibraryChecks, "TS-library");
Program ltr(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL | PO_NO_DATABASE | PO_NO_TERMINAL_IO);
ltr.parse(LibraryChecks, "TR-library");
Logger async_logger("host");
AsyncSocketIo::AsyncSocketIoController async_ctrl = AsyncSocketIo::getGlobalAsyncIoController();
async_ctrl.setLogger(async_logger);
on_exit async_ctrl.setLogger();
foreach hash<auto> i in ({"TS": lts, "TR": ltr}.pairIterator()) {
    Program p = i.value;
    p.callFunction("set_async_logger", async_logger);
    foreach string which in (("yaml-handlers", "yaml-registry", "async-controller")) {
        string fn = replace(which, "-", "_");
        printf("%s-lib-%s: %s\n", i.key, which, p.callFunction(fn));
        code c = p.callFunction("mk", which);
        auto warm;
        for (int j = 0; j < 300; ++j) {
            warm = HostCls::run(c);
        }
        printf("%s-lib-%s-closure: %s\n", i.key, which, warm);
    }
}

# 4) the process-wide settings of the standard modules that only the frame of the call checks (a caller restricted from
# process control may not change them): a Program restricted from process control calls them directly, from a closure
# that calls a function of its own that makes the call, and from a closure that makes the call itself, which the host
# calls: its code makes the call in every case
const FrameChecks = "%modern
%requires DataProvider
%requires RestSchemaActions
string sub retry_unit() {
    try {
        DataProvider::DataProviderRetryUtil::setTransportRetryDelayUnit(
            DataProvider::DataProviderRetryUtil::getTransportRetryDelayUnit());
        return \"granted\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub eager_types() {
    try {
        RestSchemaActions::RestSchemaActionSet::setEagerResponseTypes(False);
        return \"granted\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
code sub mk(string which) {
    return which == \"retry-unit\" ? string sub () { return retry_unit(); } : string sub () { return eager_types(); };
}
code sub mk_direct(string which) {
    if (which == \"retry-unit\") {
        return string sub () {
            try {
                DataProvider::DataProviderRetryUtil::setTransportRetryDelayUnit(
                    DataProvider::DataProviderRetryUtil::getTransportRetryDelayUnit());
                return \"granted\";
            } catch (hash<ExceptionInfo> ex) {
                return ex.err;
            }
        };
    }
    return string sub () {
        try {
            RestSchemaActions::RestSchemaActionSet::setEagerResponseTypes(False);
            return \"granted\";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
}
";
Program lfr(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
lfr.parse(FrameChecks, "TR-frame");
foreach string which in (("retry-unit", "eager-types")) {
    printf("TR-frame-%s: %s\n", which, lfr.callFunction(which == "retry-unit" ? "retry_unit" : "eager_types"));
    foreach string how in (("mk", "mk_direct")) {
        code c = lfr.callFunction(how, which);
        auto cold = HostCls::run(c);
        auto warm;
        for (int j = 0; j < 300; ++j) {
            warm = HostCls::run(c);
        }
        printf("TR-frame-%s-%s: %s\n", which, how, cold);
        printf("TR-frame-%s-%s-warm: %s\n", which, how, warm);
    }
}

# 5) the process-wide setters and registries of the standard modules that refuse code restricted from process control,
# called by a Program restricted from process control and by a sandboxed Program: directly, through a call reference
# that a function of a library invokes with an argument, through one that a static method of a library invokes, and
# through the closure of a library function (DataStreamUtil::ds_get_send()), cold and after many calls
const ProcessControl = "%modern
%requires FcxLib
%requires DataProvider
%requires ConnectionProvider
%requires RestSchemaActions
%requires DataStreamUtil
# the call of a setter or a registry: its error code, or \"granted\"
string sub outcome(code c) {
    try {
        auto r = c();
        if (r.typeCode() == NT_HASH && r.\"DataStream-Error\") {
            return (r.\"DataStream-Error\" =~ x/^([-A-Z]+)/)[0] ?? \"error\";
        }
        return \"granted\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# the call reference to the method and the argument of the call
list<auto> sub target(string which) {
    switch (which) {
        case \"scheme\":
            return (\\ConnectionProvider::ConnectionSchemeCache::deregisterScheme(), \"fcx-no-such-scheme\");
        case \"eager\":
            return (\\RestSchemaActions::RestSchemaActionSet::setEagerResponseTypes(), False);
    }
    return (\\DataProvider::DataProviderRetryUtil::setTransportRetryDelayUnit(),
        DataProvider::DataProviderRetryUtil::getTransportRetryDelayUnit());
}
string sub call(string which, string how) {
    (code f, auto a) = target(which);
    switch (how) {
        case \"direct\":
            return outcome(auto sub () { return f(a); });
        case \"library-function\":
            return outcome(auto sub () { return FcxLib::libcall1(f, a); });
        case \"library-static\":
            return outcome(auto sub () { return FcxLib::Lib::call1(f, a); });
    }
    # the closure of a library function, which calls the call reference with the data that it encodes
    return outcome(DataStreamUtil::ds_get_send(auto sub () { return \"fcx-no-such-scheme\"; }, f));
}
";
Program pcr(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
pcr.parse(ProcessControl, "TR-pc");
Program pcs(PO_NEW_STYLE);
pcs.setSandboxManager(new SandboxManager());
pcs.parse(ProcessControl, "TS-pc");
foreach hash<auto> i in ({"TR": pcr, "TS": pcs}.pairIterator()) {
    foreach string which in (("scheme", "eager", "retry")) {
        foreach string how in (("direct", "library-function", "library-static", "library-closure")) {
            if (how == "library-closure" && which != "scheme") {
                continue;
            }
            string cold = i.value.callFunction("call", which, how);
            string warm;
            for (int j = 0; j < 300; ++j) {
                warm = i.value.callFunction("call", which, how);
            }
            printf("%s-pc-%s-%s: %s / warm %s\n", i.key, which, how, cold, warm);
        }
    }
}

# 6) a sandboxed Program present only through what it created: an object of a host class or of a library class whose
# method the host calls, a call reference to a library function or static method that the host calls directly, through
# a builtin, in a thread and in a thread pool: the checks of library code see it
class HostChecker {
    string m() { return FcxLib::libcheck(); }
}
Program tso(PO_NEW_STYLE);
tso.setSandboxManager(new SandboxManager());
tso.parse("%modern
%requires FcxLib
object sub make_host(string cls) { return create_object(cls); }
object sub make_lib() { return new FcxLib::Checker(); }
code sub ref_lib() { return \\FcxLib::libcheck(); }
code sub ref_lib_static() { return \\FcxLib::Lib::checks(); }
", "TS-only");
tso.importClass("HostChecker");
string sub sandboxed(string checks) {
    return (checks =~ x/sandboxed=(\w+)/)[0] ?? checks;
}
object only_host = tso.callFunction("make_host", "HostChecker");
printf("TS-only-host-object: sandboxed=%s\n", sandboxed(only_host.m()));
object only_lib = tso.callFunction("make_lib");
printf("TS-only-library-object: sandboxed=%s\n", sandboxed(only_lib.m()));
code only_ref = tso.callFunction("ref_lib");
printf("TS-only-call-reference: sandboxed=%s\n", sandboxed(only_ref()));
code only_ref_static = tso.callFunction("ref_lib_static");
printf("TS-only-call-reference-static: sandboxed=%s\n", sandboxed(only_ref_static()));
printf("TS-only-builtin: sandboxed=%s\n", sandboxed(call_function(only_ref)));
Queue only_q();
background only_q.push(only_ref());
printf("TS-only-thread: sandboxed=%s\n", sandboxed(only_q.get()));
ThreadPool only_tp(1);
Queue only_q2();
only_tp.submit(sub () { only_q2.push(only_ref()); });
printf("TS-only-thread-pool: sandboxed=%s\n", sandboxed(only_q2.get()));
only_tp.stop();
