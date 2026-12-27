#!/usr/bin/env qore
# An unhandled exception whose error, description or argument is nested too deeply to be converted to text; see
# ../exception-report-deep-value.qtest
# environment: REPORT_KIND: err, desc or arg; REPORT_WHERE: main, thread, pool, program or sandbox; DEEP_LEVELS
%modern

const Kind = getenv("REPORT_KIND") ?? "arg";
const Where = getenv("REPORT_WHERE") ?? "thread";
const Levels = (getenv("DEEP_LEVELS") ?? "2000").toInt();

const Src = "
hash<auto> sub nest(int levels) {
    hash<auto> rv = {'a': 'core', 'b': 1};
    for (int i = 0; i < levels; ++i) {
        rv = {'a': rv, 'b': 1};
    }
    return rv;
}

sub raise(string kind, int levels) {
    hash<auto> v = nest(levels);
    switch (kind) {
        case 'err': throw v, 'the description';
        case 'desc': throw 'THE-ERROR', v;
        case 'arg': throw 'THE-ERROR', 'the description', v;
    }
}
";

# makes a Program with the code that raises the exception
Program sub get_program(bool sandboxed) {
    Program p(PO_NEW_STYLE);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    p.parse(Src, "child");
    return p;
}

Program p = get_program(Where == "sandbox");
code raise = sub () {
    p.callFunction("raise", Kind, Levels);
};

# the stack of the threads is small, so that fewer levels are too many
set_default_thread_stack_size(128 * 1024);
switch (Where) {
    # the report is made when the script ends
    case "main":
        raise();
        break;
    case "pool": {
        ThreadPool pool(1);
        pool.submit(raise);
        pool.stopWait();
        break;
    }
    default: {
        Counter c(1);
        background sub () {
            on_exit c.dec();
            raise();
        }();
        c.waitForZero();
        break;
    }
}
# the process goes on after the report of another thread
printf("alive\n");
