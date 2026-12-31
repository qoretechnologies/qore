#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints what library code does with the state that belongs to its caller, one line for each call through a call
# reference and through a closure of a sandboxed Program; run by ../callref-creator-questions.qtest

%modern

%requires CallerState
%requires FsUtil

const TenantCode = "
%modern
code sub reference(object o, string method) {
    switch (method) {
        case 'startTimer': return \\o.startTimer();
        case 'cancelTimer': return \\o.cancelTimer();
        case 'useTerminal': return \\o.useTerminal();
        case 'getValue': return \\o.getValue();
        case 'countThreads': return \\o.countThreads();
        case 'getTempDir': return \\o.getTempDir();
        case 'getDomain': return \\o.getDomain();
        case 'pushCaller': return \\o.pushCaller();
        case 'pushLaterCaller': return \\o.pushLaterCaller();
        case 'same': return \\o.same();
        case 'startLaterTimer': return \\o.startLaterTimer();
        case 'startSubmittedTimer': return \\o.startSubmittedTimer();
        case 'getCapturedCaller': return \\o.getCapturedCaller();
        case 'capture': return \\o.capture();
        case 'callBack': return \\o.callBack();
        case 'useTerminalLater': return \\o.useTerminalLater();
        case 'useTerminalSubmitted': return \\o.useTerminalSubmitted();
    }
    throw 'METHOD-ERROR', method;
}
code sub closure(object o, string method) {
    switch (method) {
        case 'startTimer': return string sub () { return o.startTimer(); };
        case 'cancelTimer': return string sub () { return o.cancelTimer(); };
        case 'useTerminal': return string sub () { return o.useTerminal(); };
        case 'getValue': return string sub () { return o.getValue(); };
        case 'countThreads': return string sub () { return o.countThreads(); };
        case 'getTempDir': return string sub () { return o.getTempDir(); };
        case 'pushCaller': return nothing sub () { o.pushCaller(); };
        case 'pushLaterCaller': return nothing sub () { o.pushLaterCaller(); };
        case 'same': return auto sub (auto value) { return o.same(value); };
        case 'startLaterTimer': return string sub () { return o.startLaterTimer(); };
        case 'startSubmittedTimer': return string sub () { return o.startSubmittedTimer(); };
        case 'getCapturedCaller': return string sub () { return o.getCapturedCaller(); };
        case 'capture': return nothing sub () { o.capture(); };
        case 'callBack': return nothing sub () { o.callBack(); };
        case 'useTerminalLater': return string sub () { return o.useTerminalLater(); };
        case 'useTerminalSubmitted': return string sub () { return o.useTerminalSubmitted(); };
    }
    throw 'METHOD-ERROR', method;
}
auto sub run(code c) { return c(); }
auto sub run_lent(Program p, code c) { return p.callFunction('run', c); }
string sub start_timer(object o) { return o.startTimer(); }
string sub cancel_timer(object o) { return o.cancelTimer(); }
string sub set_value(object o, string value) { return o.setValue(value); }
sub park(Counter parked, Counter stop) { background sub () { parked.dec(); stop.waitForZero(); }(); }
";

# holds the temporary directories of the Programs
our TmpDir tmpdir();

Program sub new_program(string name, int po, bool sandboxed) {
    Program p(PO_NEW_STYLE | po);
    p.loadModule("CallerState");
    if (sandboxed) {
        SandboxManager sm();
        sm.setIsolationDomain(name + "-domain");
        p.setSandboxManager(sm);
    }
    string dir = tmpdir.path + DirSep + name;
    mkdir(dir);
    p.setTempDir(dir);
    p.parse(TenantCode, name);
    return p;
}

sub show(string question, string runner, string kind, code c) {
    string answer;
    try {
        answer = c();
    } catch (hash<ExceptionInfo> ex) {
        answer = ex.err;
    }
    printf("%s|%s|%s|%s\n", question, runner, kind, answer);
}

Program host = new_program("host", 0, False);
Program creator = new_program("creator", 0, True);
Program silent = new_program("silent", PO_NO_TERMINAL_IO, True);
Program caller = new_program("caller", 0, True);
# a sandboxed Program that is refused external information: a call of the host's code is made for it
Program borrower = new_program("borrower", PO_NO_EXTERNAL_INFO, True);

# another one with the restrictions of the silent one
Program quiet = new_program("quiet", PO_NO_TERMINAL_IO, True);

hash<string, code> runners = {
    "host": auto sub (code c) { return c(); },
    "tenant": auto sub (code c) { return caller.callFunction("run", c); },
};

# each Program has a value of its own
Stateful values();
values.setValue("of the host");
creator.callFunction("set_value", values, "of the creator");
caller.callFunction("set_value", values, "of the caller");

# two threads of the creator, one of the caller and three of the host; the thread that asks counts as well
Counter parked(9);
Counter stop(1);
creator.callFunction("park", parked, stop);
creator.callFunction("park", parked, stop);
caller.callFunction("park", parked, stop);
host.callFunction("park", parked, stop);
host.callFunction("park", parked, stop);
host.callFunction("park", parked, stop);
# two threads of a Program with restrictions, and one of another one
silent.callFunction("park", parked, stop);
silent.callFunction("park", parked, stop);
quiet.callFunction("park", parked, stop);
parked.waitForZero();

foreach string kind in (("reference", "closure")) {
    foreach hash<auto> i in (runners.pairIterator()) {
        code run = i.value;
        # a timer that the reference starts belongs to the creator
        foreach string by_whom in (("creator", "caller")) {
            Stateful o();
            run(creator.callFunction(kind, o, "startTimer"));
            Program p = by_whom == "creator" ? creator : caller;
            show("timer started, cancelled by the " + by_whom, i.key, kind, string sub () {
                return p.callFunction("cancel_timer", o);
            });
            o.cancelTimer();
        }
        # and it cancels only the creator's timers
        foreach string of_whom in (("creator", "caller")) {
            Stateful o();
            (of_whom == "creator" ? creator : caller).callFunction("start_timer", o);
            show("cancels a timer of the " + of_whom, i.key, kind, string sub () {
                return run(creator.callFunction(kind, o, "cancelTimer"));
            });
            o.cancelTimer();
        }
        # and one of a Program with restrictions that the library does not have
        {
            Stateful o();
            run(silent.callFunction(kind, o, "startTimer"));
            show("timer of a restricted Program", i.key, kind, string sub () {
                return silent.callFunction("cancel_timer", o);
            });
            o.cancelTimer();
            silent.callFunction("start_timer", o);
            show("cancels a timer of a restricted Program", i.key, kind, string sub () {
                return run(silent.callFunction(kind, o, "cancelTimer"));
            });
            o.cancelTimer();
        }
        show("terminal", i.key, kind, string sub () { return run(silent.callFunction(kind, values, "useTerminal")); });
        show("terminal of others", i.key, kind, string sub () {
            return run(creator.callFunction(kind, values, "useTerminal"));
        });
        show("value", i.key, kind, string sub () { return run(creator.callFunction(kind, values, "getValue")); });
        show("threads", i.key, kind, string sub () {
            return run(creator.callFunction(kind, values, "countThreads"));
        });
    }
    # the Program that calls the reference has restrictions as well
    show("threads of a restricted Program", "restricted tenant", kind, string sub () {
        return quiet.callFunction("run", silent.callFunction(kind, values, "countThreads"));
    });
    # work that the library starts for the call starts the timer; none can be started for two tenants together
    foreach string method in (("startLaterTimer", "startSubmittedTimer")) {
        Stateful o();
        creator.callFunction(kind, o, method)();
        show(method + ", cancelled by the creator", "host", kind, string sub () {
            return creator.callFunction("cancel_timer", o);
        });
        o.cancelTimer();
    }
    # and has the restrictions of the Program
    foreach string method in (("useTerminalLater", "useTerminalSubmitted")) {
        show(method, "host", kind, string sub () { return silent.callFunction(kind, values, method)(); });
        show(method + " of others", "host", kind, string sub () { return creator.callFunction(kind, values, method)(); });
    }
    # library code that continues a call has the caller of that call: the host, whose code the library called for the
    # creator, or the creator itself
    foreach string name in (("host", "creator")) {
        Stateful o();
        if (name == "host") {
            o.callback = sub () { o.capture(); };
        }
        creator.callFunction(kind, o, name == "host" ? "callBack" : "capture")();
        show("continues a call of the " + name, "host", kind, string sub () {
            string rv = creator.callFunction(kind, o, "getCapturedCaller")();
            return rv == creator.getProgramId().toString() ? "creator" : rv == o.getCaller()
                ? "host" : rv;
        });
    }
    # the code of a host Program that is called for a borrower
    show("temporary directory", "lent", kind, string sub () {
        return borrower.callFunction("run_lent", host, creator.callFunction(kind, values, "getTempDir"));
    });
    # threads without a caller
    foreach string method in (("pushCaller", "pushLaterCaller")) {
        foreach string runner in (("timer", "dispatcher")) {
            Stateful o();
            code c = creator.callFunction(kind, o, method);
            if (runner == "timer") {
                AsyncIoController::addTimerDelay(1ms, c);
            } else {
                Dispatcher::q.push(c);
            }
            hash<auto> h = o.answers.get(30s);
            show(method, runner, kind, string sub () {
                return sprintf("%s%s", h.id == creator.getProgramId() ? "creator" : exists h.id ? "other" : "none",
                    h.sandboxed ? ", sandboxed" : "");
            });
        }
    }
    # the arguments of the call are the caller's
    code same = creator.callFunction(kind, values, "same");
    show("argument", "host", kind, string sub () {
        return same(SandboxManager::isSandboxed()) ? "sandboxed" : "not sandboxed";
    });
}
stop.dec();

# the entry handler of the creator deletes the object of the reference
{
    Program p = new_program("deleting", 0, False);
    Stateful o();
    code c = p.callFunction("reference", o, "same");
    p.setThreadEntryHandler(sub () { delete o; }, sub () {});
    show("object deleted on entry", "host", "reference", string sub () { return c("called"); });
    p.setThreadEntryHandler(NOTHING, NOTHING);
}

# a reference is the code of its creator also after the creator was deleted
{
    Program p = new_program("deleted", 0, True);
    code c = p.callFunction("reference", values, "getDomain");
    delete p;
    show("creator deleted", "host", "reference", string sub () { return c(); });
}

# the library's thread would keep the process
Dispatcher::stop();
