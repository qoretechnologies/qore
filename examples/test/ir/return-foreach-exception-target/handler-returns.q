# exits of each kind out of the body of a foreach over a reference and over a value whose block has a handler that
# returns: the code of the handler is lowered in the place of the exit, and its return leaves the loop from there; the
# element recorded for the list of the reference must raise outside the block that the exit has left
%modern

our list<string> log = ();
our int g = 0;

# how the body is left: at its end, with a break, or with an exit out of its catch block
const End = 0;
const Break = 1;
const CatchContinue = 2;
const CatchBreak = 3;
const CatchReturn = 4;

class D {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        log += "~" + name;
    }
}

string sub tag(string s, int i) {
    return s + i;
}

# a return alone
sub ref_return(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a string literal and a concatenation
sub ref_literal(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                log += "h" + v;
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a list literal, a hash literal and a string conversion
sub ref_containers(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                hash<auto> h = {"a": (v, "s" + v), "b": string(v)};
                log += h.a[1] + h.b;
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a call with arguments, in the handler and as its condition
sub ref_call(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                log += tag("c", v);
                if (tag("x", v) == "x12") { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a catch block in the handler
sub ref_try(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                try { throw "B" + v; } catch (hash<ExceptionInfo> e) {
                    log += e.err;
                    if (v == 12) { return; }
                }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a handler in the handler, which returns
sub ref_nested(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                on_exit { log += "n" + v; if (v == 12) { return; } }
                log += "m" + v;
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a loop in the handler
sub ref_loop(reference<list<int>> l, int how) {
    foreach int v in (\l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                foreach int w in (v, 5) { on_exit { if (w == 12) { return; } } log += "w" + w; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return alone
sub refglobal_return(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                if (g == 12) { return; }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a string literal and a concatenation
sub refglobal_literal(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                log += "h" + g;
                if (g == 12) { return; }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a list literal, a hash literal and a string conversion
sub refglobal_containers(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                hash<auto> h = {"a": (g, "s" + g), "b": string(g)};
                log += h.a[1] + h.b;
                if (g == 12) { return; }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a call with arguments, in the handler and as its condition
sub refglobal_call(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                log += tag("c", g);
                if (tag("x", g) == "x12") { return; }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a catch block in the handler
sub refglobal_try(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                try { throw "B" + g; } catch (hash<ExceptionInfo> e) {
                    log += e.err;
                    if (g == 12) { return; }
                }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a handler in the handler, which returns
sub refglobal_nested(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                on_exit { log += "n" + g; if (g == 12) { return; } }
                log += "m" + g;
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a loop in the handler
sub refglobal_loop(reference<list<int>> l, int how) {
    foreach g in (\l) {
        g += 10;
        D d(tag("d", g));
        {
            on_exit {
                foreach int w in (g, 5) { on_exit { if (w == 12) { return; } } log += "w" + w; }
            }
            if (how == Break && g == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + g; }
                log += "b" + g;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, g);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return alone
sub value_return(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a string literal and a concatenation
sub value_literal(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                log += "h" + v;
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a list literal, a hash literal and a string conversion
sub value_containers(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                hash<auto> h = {"a": (v, "s" + v), "b": string(v)};
                log += h.a[1] + h.b;
                if (v == 12) { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a call with arguments, in the handler and as its condition
sub value_call(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                log += tag("c", v);
                if (tag("x", v) == "x12") { return; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a catch block in the handler
sub value_try(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                try { throw "B" + v; } catch (hash<ExceptionInfo> e) {
                    log += e.err;
                    if (v == 12) { return; }
                }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a handler in the handler, which returns
sub value_nested(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                on_exit { log += "n" + v; if (v == 12) { return; } }
                log += "m" + v;
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

# a return out of a loop in the handler
sub value_loop(list<int> l, int how) {
    foreach int v in (l) {
        v += 10;
        D d(tag("d", v));
        {
            on_exit {
                foreach int w in (v, 5) { on_exit { if (w == 12) { return; } } log += "w" + w; }
            }
            if (how == Break && v == 13) { break; }
            try {
                if (how >= CatchContinue) { throw "A" + v; }
                log += "b" + v;
            } catch (hash<ExceptionInfo> ex) {
                log += tag(ex.err, v);
                if (how == CatchContinue) { continue; }
                if (how == CatchBreak) { break; }
                return;
            }
        }
    }
    log += "after";
}

foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_return(\l, how);
        printf("ref_return %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_literal(\l, how);
        printf("ref_literal %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_containers(\l, how);
        printf("ref_containers %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_call(\l, how);
        printf("ref_call %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_try(\l, how);
        printf("ref_try %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_nested(\l, how);
        printf("ref_nested %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        ref_loop(\l, how);
        printf("ref_loop %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_return(\l, how);
        printf("refglobal_return %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_literal(\l, how);
        printf("refglobal_literal %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_containers(\l, how);
        printf("refglobal_containers %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_call(\l, how);
        printf("refglobal_call %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_try(\l, how);
        printf("refglobal_try %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_nested(\l, how);
        printf("refglobal_nested %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        refglobal_loop(\l, how);
        printf("refglobal_loop %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_return(l, how);
        printf("value_return %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_literal(l, how);
        printf("value_literal %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_containers(l, how);
        printf("value_containers %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_call(l, how);
        printf("value_call %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_try(l, how);
        printf("value_try %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_nested(l, how);
        printf("value_nested %d %y %y\n", how, log, l);
    }
}
foreach list<int> start in (((1, 2, 3), (4, 3))) {
    foreach int how in (End, Break, CatchContinue, CatchBreak, CatchReturn) {
        list<int> l = start;
        log = ();
        value_loop(l, how);
        printf("value_loop %d %y %y\n", how, log, l);
    }
}
