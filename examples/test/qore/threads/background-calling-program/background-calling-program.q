# -*- mode: qore; indent-tabs-mode: nil -*-
# run by BackgroundCallingProgram.qc: what the code of a thread sees that the code of a module starts, for the first
# and for later starts (qore#9827)

%modern
%no-child-restrictions
%requires BackgroundCallingLib

#! functions of this Program that the other Programs call
object sub make() {
    return new BackgroundCallingLib::Starter();
}

hash<auto> sub check(object s, string form) {
    return s.check(form);
}

#! the same forms of a call in a Program of its own
const Source = "%modern
%requires BackgroundCallingLib
#! module code that a handler or the expression of background calls
string sub on_exit_call() { string rv; { on_exit rv = application(); int i = 1; } return rv; }
string sub on_success_call() { string rv; { on_success rv = application(); int i = 1; } return rv; }
string sub on_exit_exception() { string rv; try { on_exit rv = application(); throw \"E\"; } catch () {} return rv; }
string sub on_error_call() { string rv; try { on_error rv = application(); throw \"E\"; } catch () {} return rv; }
string sub background_call() { Queue q(); background q.push(application()); return q.get(60s); }
string sub direct_call() { return application(); }
int sub timer_direct() { return add_timer(); }
int sub timer_on_exit() { int rv; { on_exit rv = add_timer(); int i = 1; } return rv; }
int sub timer_on_exit_exception() { int rv; try { on_exit rv = add_timer(); throw \"E\"; } catch () {} return rv; }
int sub timer_on_error() { int rv; try { on_error rv = add_timer(); throw \"E\"; } catch () {} return rv; }
int sub timer_background() { Queue q(); background q.push(add_timer()); return q.get(60s); }
bool sub cancel_direct(int id) { return cancel_timer(id); }
bool sub cancel_on_exit(int id) { bool rv; { on_exit rv = cancel_timer(id); int i = 1; } return rv; }
bool sub cancel_on_exit_exception(int id) { bool rv; try { on_exit rv = cancel_timer(id); throw \"E\"; } catch () {} return rv; }
bool sub cancel_on_error(int id) { bool rv; try { on_error rv = cancel_timer(id); throw \"E\"; } catch () {} return rv; }
bool sub cancel_background(int id) { Queue q(); background q.push(cancel_timer(id)); return q.get(60s); }
CallContext sub own_context() { return get_context(); }
string sub context_on_exit(CallContext c) { string rv; { on_exit rv = run_in_context(c); int i = 1; } return rv; }
string sub context_on_exit_exception(CallContext c) { string rv; try { on_exit rv = run_in_context(c); throw \"E\"; } catch () {} return rv; }
string sub context_on_error(CallContext c) { string rv; try { on_error rv = run_in_context(c); throw \"E\"; } catch () {} return rv; }
string sub context_background(CallContext c) { Queue q(); background q.push(run_in_context(c)); return q.get(60s); }
list<string> sub contexts(CallContext c) {
    return (run_in_context(c), context_on_exit(c), context_on_exit_exception(c), context_on_error(c), context_background(c));
}
#! cancels the timers that module code adds for the Program in each form, then has module code cancel one in each form
list<bool> sub timers() {
    return (map AsyncIoController::cancelTimer($1), (timer_direct(), timer_on_exit(), timer_on_exit_exception(),
        timer_on_error(), timer_background()))
        + (cancel_direct(timer_direct()), cancel_on_exit(timer_direct()), cancel_on_exit_exception(timer_direct()),
        cancel_on_error(timer_direct()), cancel_background(timer_direct()));
}
list<string> sub applications() {
    return (direct_call(), on_exit_call(), on_success_call(), on_exit_exception(), on_error_call(), background_call());
}
sub look(Queue t, Queue r) {
    CallContext ctx = t.get();
    string rv;
    try {
        rv = with_call_context(ctx, string sub () { return \"ran\"; });
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    r.push(rv);
}
nothing sub call(code<nothing()> c) { c(); }
class C {
    static s(Queue t, Queue r) { look(t, r); }
    static c(code<nothing()> c) { c(); }
    m(Queue t, Queue r) { look(t, r); }
}
string sub own(int form) {
    Queue t();
    Queue r();
    C o();
    code f = \\call();
    code m = \\o.m();
    switch (form) {
        case 0: background look(t, r); break;
        case 1: background call(sub () { look(t, r); }); break;
        case 2: background C::s(t, r); break;
        case 3: background C::c(sub () { look(t, r); }); break;
        case 4: background o.m(t, r); break;
        case 5: background sub () { look(t, r); }(); break;
        case 6: background f(sub () { look(t, r); }); break;
        case 7: background m(t, r); break;
    }
    t.push(get_call_context());
    return r.get(60s);
}
object sub make_here() { return make(); }
hash<auto> sub check_here(object s, string form) { return check(s, form); }
";

sub main() {
    # the async I/O controller has work while the program runs, so that none of its threads ends between two timers
    int timer = AsyncIoController::addTimerDelay(1D, True);
    on_exit AsyncIoController::cancelTimer(timer);
    # the starts of all Programs are made at the same places of the module's code
    for (int start = 1; start <= 3; ++start) {
        foreach bool sandbox in (False, True) {
            Program p(PO_NO_CHILD_PO_RESTRICTIONS | (sandbox ? PO_NO_EXTERNAL_INFO : 0));
            if (sandbox) {
                SandboxManager sm();
                sm.setFilesystemDefaultPolicy(False);
                p.setSandboxManager(sm);
            }
            p.importFunction("make");
            p.importFunction("check");
            p.parse(Source, "p");
            object s = p.callFunction("make_here");
            foreach string form in (BackgroundCallingLib::Starter::Forms) {
                hash<auto> h = p.callFunction("check_here", s, form);
                printf("%s, start %d, %s: %s, for %d, restricted %y\n", sandbox ? "sandbox" : "no sandbox", start, form,
                    h.work, h."started for", h.restricted);
            }
            printf("%s, start %d, code of the Program: %s\n", sandbox ? "sandbox" : "no sandbox", start,
                (map p.callFunction("own", $1), xrange(8)).join(" "));
            printf("%s, start %d, module code called by it: %s\n", sandbox ? "sandbox" : "no sandbox", start,
                p.callFunction("applications").join(" "));
            printf("%s, start %d, own context: %s\n", sandbox ? "sandbox" : "no sandbox", start,
                p.callFunction("contexts", p.callFunction("own_context")).join(" "));
            # another Program with the same sandbox
            Program other(PO_NO_CHILD_PO_RESTRICTIONS | (sandbox ? PO_NO_EXTERNAL_INFO : 0));
            if (sandbox) {
                other.setSandboxManager(p.getSandboxManager());
            }
            other.parse("%modern\n%requires BackgroundCallingLib\nCallContext sub own_context() { return get_context(); }", "o");
            printf("%s, start %d, context of another Program: %s\n", sandbox ? "sandbox" : "no sandbox", start,
                p.callFunction("contexts", other.callFunction("own_context")).join(" "));
            printf("%s, start %d, timers canceled: %s\n", sandbox ? "sandbox" : "no sandbox", start,
                (map $1 ? "yes" : "no", p.callFunction("timers")).join(" "));
        }
    }
}
main();
