#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of program-embedded-logic-modules.qtest (qore#9125): the methods of the EMBEDDED_LOGIC domain that
# library module code calls for code restricted with PO_NO_EMBEDDED_LOGIC; takes the execution mode of the Programs
# that it creates as its argument and prints one "<caller>.<case>=ok" line per check, or "<caller>.<case>=<the
# difference>"; needs the directory of the test modules and the qlib directory in QORE_MODULE_DIR, so that the modules
# are library modules

%modern
%no-child-restrictions

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

const Refused = "INVALID-FUNCTION-ACCESS:EMBEDDED_LOGIC";

#! the code of the calling Programs
const CallerSource = "
%requires PelProbe
%requires PelProbeDeclared
%requires WebUtil
%requires Logger
%requires DatasourceProvider
%requires DataProvider
%requires QoreRepl

auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /EMBEDDED_LOGIC/ ? \":EMBEDDED_LOGIC\" : \": \" + ex.desc);
    }
}

hash<auto> sub t(Program given) {
    return {
        \"own_typed\": run(auto sub () { return PelProbe::own_typed(); }),
        \"own_untyped\": run(auto sub () { return PelProbe::own_untyped(); }),
        \"given_typed\": run(auto sub () { return PelProbe::given_typed(given); }),
        \"given_untyped\": run(auto sub () { return PelProbe::given_untyped(given); }),
        \"declared_own_untyped\": run(auto sub () { return PelProbeDeclared::own_untyped(); }),
        \"declared_given_untyped\": run(auto sub () { return PelProbeDeclared::given_untyped(given); }),
        \"webutil\": run(auto sub () {
            StaticTemplateManager stm();
            stm.add(\"x.html\", \"<p>{{ 1 + 1 }}</p>\");
            return stm.render(\"x.html\", {}).body;
        }),
        \"logger\": run(auto sub () {
            Logger logger(\"pel\", LoggerLevel::getLevelInfo());
            logger.addAppender(new LoggerAppenderNull());
            logger.info(\"message %d\", 1);
            return logger.getName();
        }),
        \"datasourceprovider\": run(auto sub () {
            return DatasourceProvider::get_ds_string(\"pgsql:user/pass@db\");
        }),
        \"dataprovider\": run(auto sub () {
            return AbstractDataProviderType::get(StringType).getName();
        }),
        # the REPL parses and runs code in the Program that the caller gives (create_object() is resolved at run
        # time; a typed construction is refused at parse time)
        \"qorerepl\": run(auto sub () {
            object repl = create_object(\"QoreRepl::QoreRepl\", {\"program\": given});
            return repl.eval(\"f() + 1\").value;
        }),
    };
}
";

#! the results that do not depend on the caller
const Common = {
    "own_typed": 1,
    "given_typed": 1,
    # the module declares the domain, which relieves its own code (the runner check of the modules in qlib refuses
    # a call on a Program that the caller gives in a public function of a module, whatever domains it declares)
    "declared_own_untyped": 2,
    "declared_given_untyped": 1,
    "webutil": "<p>2</p>",
    "logger": "pel",
    "datasourceprovider": "pgsql:user/pass@db",
    "dataprovider": "string",
};

#! the callers: their options, whether a sandbox governs them, and the results that depend on them; a call resolved
#! at run time in the module's code is checked against the restrictions of a sandboxed caller only
const Callers = {
    "restricted-sandboxed": {"po": PO_NO_EMBEDDED_LOGIC, "sandbox": True, "own_untyped": Refused,
        "given_untyped": Refused, "qorerepl": Refused},
    "restricted": {"po": PO_NO_EMBEDDED_LOGIC, "sandbox": False, "own_untyped": 2, "given_untyped": 1,
        "qorerepl": Refused},
    "sandboxed": {"po": 0, "sandbox": True, "own_untyped": 2, "given_untyped": 1, "qorerepl": 2},
};

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

# the REPL case parses more code in it
Program given(PO_MODERN | PO_ALLOW_REPARSE);
given.setExecMode(mode);
given.parse("int sub f() { return 1; }", "given");

foreach hash<auto> i in (Callers.pairIterator()) {
    Program c(PO_MODERN | i.value.po);
    c.setExecMode(mode);
    if (i.value.sandbox) {
        c.setSandboxManager(new SandboxManager());
    }
    c.parse(CallerSource, i.key);
    hash<auto> r = c.callFunction("t", given);
    hash<auto> expected = Common + i.value{"own_untyped", "given_untyped", "qorerepl"};
    foreach string k in (sort(keys expected)) {
        printf("%s.%s=%s\n", i.key, k, expected{k} === r{k} ? "ok" : sprintf("expected %y, got %y", expected{k},
            r{k}));
    }
}
