# -*- mode: qore; indent-tabs-mode: nil -*-
# run by BackgroundCallingProgram.qc: the state of module code, and of the code of a module that it calls, by functional
# domain and by the form in which the code of a Program calls it (qore#9827)

%modern
%no-child-restrictions
%requires BackgroundCallingLib

const Domains = {
    "process control": PO_NO_PROCESS_CONTROL,
    "network": PO_NO_NETWORK,
    "external process": PO_NO_EXTERNAL_PROCESS,
    "filesystem": PO_NO_FILESYSTEM,
    "thread class": PO_NO_THREAD_CLASSES,
    "thread control": PO_NO_THREAD_CONTROL,
    "database": PO_NO_DATABASE,
    "GUI": PO_NO_GUI,
    "terminal I/O": PO_NO_TERMINAL_IO,
    "external information": PO_NO_EXTERNAL_INFO,
    "environment": PO_NO_EXTERNAL_INFO,
    "thread information": PO_NO_THREAD_INFO,
    "locale control": PO_NO_LOCALE_CONTROL,
    "modules": PO_NO_MODULES,
    "embedded logic": PO_NO_EMBEDDED_LOGIC,
    "uncontrolled APIs": PO_NO_UNCONTROLLED_APIS,
    "reflection": PO_NO_REFLECTION,
    "none": 0,
};

const Source = "%modern
class OnDestroy {
    private {
        string d;
        Out o;
    }
    constructor(string d, Out o) { self.d = d; self.o = o; }
    destructor() { o.rv = calling_domain(d); }
}
class Out {
    public {
        string rv = \"no value\";
    }
    method_handler(string d) { on_error rv = calling_domain(d); throw \"E\"; }
    static static_handler(string d, Out o) { on_error o.rv = calling_domain(d); throw \"E\"; }
    set(string d) { rv = calling_domain(d); }
}
class Items inherits AbstractIterator {
    private {
        string d;
        int n = 0;
    }
    constructor(string d) { self.d = d; }
    bool next() { return ++n == 1; }
    bool valid() { return n == 1; }
    auto getValue() { return calling_domain(d); }
}
sub direct(string d, Out o) { o.rv = calling_domain(d); }
sub on_exit_normal(string d, Out o) { on_exit o.rv = calling_domain(d); int i = 1; }
sub on_success_normal(string d, Out o) { on_success o.rv = calling_domain(d); int i = 1; }
sub on_exit_exception(string d, Out o) { on_exit o.rv = calling_domain(d); throw \"E\"; }
sub on_error_exception(string d, Out o) { on_error o.rv = calling_domain(d); throw \"E\"; }
sub local_handler(string d, Out o) { try { on_error o.rv = calling_domain(d); throw \"E\"; } catch () {} }
sub on_exit_return(string d, Out o) { on_exit o.rv = calling_domain(d); if (d) return; o.rv = \"\"; }
sub on_exit_loop(string d, Out o) { while (True) { on_exit o.rv = calling_domain(d); break; } }
sub nested_handler(string d, Out o) {
    on_error { try { on_error o.rv = calling_domain(d); throw \"F\"; } catch () {} }
    throw \"E\";
}
sub catch_block(string d, Out o) { try { throw \"E\"; } catch () { o.rv = calling_domain(d); } }
sub method_in_handler(string d, Out o) { on_error o.set(d); throw \"E\"; }
sub method_of_handler(string d, Out o) { o.method_handler(d); }
sub static_method_of_handler(string d, Out o) { Out::static_handler(d, o); }
sub closure_handler(string d, Out o) { code c = sub () { on_error o.rv = calling_domain(d); throw \"E\"; }; c(); }
sub closure_in_handler(string d, Out o) { code c = sub () { o.rv = calling_domain(d); }; on_error c(); throw \"E\"; }
sub map_in_handler(string d, Out o) { on_error map o.rv = calling_domain($1), (d,); throw \"E\"; }
sub sort_in_handler(string d, Out o) {
    on_error sort((2, 1), int sub (int a, int b) { o.rv = calling_domain(d); return a <=> b; });
    throw \"E\";
}
sub select_in_handler(string d, Out o) { on_error { list<auto> l = select (1,), exists (o.rv = calling_domain(d)); } throw \"E\"; }
sub iterator_in_handler(string d, Out o) { on_error map o.rv = $1, new Items(d); throw \"E\"; }
sub foreach_in_handler(string d, Out o) { on_error foreach auto i in (new Items(d)) { o.rv = i; } throw \"E\"; }
sub call_function_in_handler(string d, Out o) { on_error o.rv = call_function(\\calling_domain(), d); throw \"E\"; }
sub reference_in_handler(string d, Out o) { code c = \\calling_domain(); on_error o.rv = c(d); throw \"E\"; }
sub destructor_normal(string d, Out o) { OnDestroy x(d, o); }
sub destructor_exception(string d, Out o) { OnDestroy x(d, o); throw \"E\"; }
sub destructor_in_handler(string d, Out o) { on_error { OnDestroy x(d, o); } throw \"E\"; }
sub in_background(string d, Out o, *code done, *code wait) { background background_call(d, o, done); }
sub background_call(string d, Out o, *code done, *code wait) { on_exit done(); o.rv = calling_domain(d); }
sub background_argument(string d, Out o, *code done, *code wait) { background take(calling_domain(d), o, done); }
sub take(string rv, Out o, *code done, *code wait) { o.rv = rv; done(); }
sub background_handler(string d, Out o, *code done, *code wait) { background background_error(d, o, done); }
sub background_error(string d, Out o, *code done, *code wait) { on_exit done(); try { on_error o.rv = calling_domain(d); throw \"E\"; } catch () {} }
sub background_exit(string d, Out o, *code done, *code wait) { background exit_call(d, o, done); }
sub exit_call(string d, Out o, *code done, *code wait) { on_exit { o.rv = calling_domain(d); done(); } thread_exit; }
string sub run_in_module(string form, string d) { return in_module(form, d); }
string sub run(string form, string d, *code done, *code wait) {
    Out o();
    try {
        call_function(form, d, o, done, wait);
    } catch () {
    }
    if (done) {
        wait();
    }
    return o.rv;
}
";

#! top-level code that calls module code several times
const TopLevelSource = "%modern
our list<string> results;
for (int i = 0; i < 4; ++i) {
    results += calling_domain(\"DOMAIN\");
}
";

const Forms = ("direct", "on_exit_normal", "on_success_normal", "on_exit_exception", "on_error_exception", "local_handler",
    "on_exit_return", "on_exit_loop", "nested_handler", "catch_block", "method_in_handler", "method_of_handler",
    "static_method_of_handler", "closure_handler", "closure_in_handler", "map_in_handler", "sort_in_handler",
    "select_in_handler", "iterator_in_handler", "foreach_in_handler", "call_function_in_handler", "reference_in_handler",
    "destructor_normal", "destructor_exception", "destructor_in_handler");
const ThreadForms = ("in_background", "background_argument", "background_handler", "background_exit");

sub main() {
    foreach hash<auto> i in (Domains.pairIterator()) {
        Program p(PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager sm();
        # the manager allows what the options decide
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        p.setSandboxManager(sm);
        p.loadModule("BackgroundCallingLib");
        # the thread forms cannot be parsed by a Program that may not control threads
        bool threads = i.value != PO_NO_THREAD_CONTROL;
        string source = threads ? Source : (select Source.split("\n"), $1 !~ /background|thread_exit/).join("\n");
        p.setParseOptions(i.value);
        p.parse(source, "p");
        # top-level code
        Program top(PO_NO_CHILD_PO_RESTRICTIONS);
        top.setSandboxManager(sm);
        top.loadModule("BackgroundCallingLib");
        top.setParseOptions(i.value);
        top.parse(replace(TopLevelSource, "DOMAIN", i.key), "top");
        top.run();
        string first = p.callFunction("run", "direct", i.key);
        foreach string rv in (top.getGlobalVariable("results")) {
            printf("%s, top-level code, call %d: %s\n", i.key, $# + 1,
                rv == first ? "as a direct call" : rv + ", direct call: " + first);
        }
        for (int n = 1; n <= 4; ++n) {
            string direct = p.callFunction("run", "direct", i.key);
            int same = 0;
            foreach string form in (Forms + (threads ? ThreadForms : ())) {
                *Counter done = inlist(form, ThreadForms) ? new Counter(1) : NOTHING;
                string rv = p.callFunction("run", form, i.key, done ? sub () { done.dec(); } : NOTHING,
                    done ? sub () { done.waitForZero(); } : NOTHING);
                if (rv == direct) {
                    ++same;
                } else {
                    printf("%s, call %d, %s: %s, direct call: %s\n", i.key, n, form, rv, direct);
                }
            }
            printf("%s, call %d: %s, %d forms\n", i.key, n, direct, same);
            # in module code; a thread that it starts runs for no application
            same = 0;
            foreach string form in (BackgroundCallingLib::ModuleForms) {
                string rv = p.callFunction("run_in_module", form, i.key);
                if (rv == (form =~ /^background/ ? "no " : "") + direct) {
                    ++same;
                } else {
                    printf("%s, call %d, module code, %s: %s, direct call: %s\n", i.key, n, form, rv, direct);
                }
            }
            printf("%s, call %d: %d forms in module code\n", i.key, n, same);
        }
    }
}
main();
