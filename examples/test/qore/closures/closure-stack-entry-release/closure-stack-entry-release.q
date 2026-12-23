#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The fixture of closure-stack-entry-release.qtest: see there; prints one line per check

%modern
%no-child-restrictions

#! the time limit of each wait; one that runs out is an error, never a retry
const Timeout = 60s;

#! the closure-bound locals of a destructor of kind "many": more than the spare blocks of the stack keep (16 of 64)
const ManyLocals = 700;

#! the number of variables below the entry, from an empty block to one past a full one, for the frames of a call
const Offsets = 34;

#! what the destructors did, by kind
our hash<string, int> destroyed;
#! the thread that ran the last destructor
our int destroyed_tid;
#! the number of destructors whose own closure-bound locals had the wrong values
our int destructor_errors = 0;

#! an object whose destructor uses the closure variable stack
class Probe {
    private {
        string kind;
    }

    constructor(string kind) {
        self.kind = kind;
    }

    destructor() {
        switch (kind) {
            # closure-bound locals only
            case "locals":
                if (Probe::locals("a", "b") != "ax,by") {
                    ++destructor_errors;
                }
                break;
            # calls without closure-bound locals: only the boundaries of their frames
            case "frames":
                if (Probe::frames(5) != 5) {
                    ++destructor_errors;
                }
                break;
            # more than a block of the stack
            case "block":
                if (Probe::deep(80) != 80) {
                    ++destructor_errors;
                }
                break;
            # more blocks than the stack keeps for reuse
            case "many":
                if (Probe::deep(ManyLocals) != ManyLocals) {
                    ++destructor_errors;
                }
                break;
            # an exception that leaves a frame with closure-bound locals
            case "exception":
                try {
                    Probe::raise();
                    ++destructor_errors;
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "PROBE" || ex.desc != "1x") {
                        ++destructor_errors;
                    }
                }
                break;
        }
        destroyed_tid = gettid();
        destroyed{kind} = (destroyed{kind} ?? 0) + 1;
    }

    private static string locals(string a, string b) {
        auto x = a;
        auto y = b;
        code f = sub () { x += "x"; y += "y"; };
        f();
        return x + "," + y;
    }

    private static int frames(int levels) {
        return levels ? 1 + Probe::frames(levels - 1) : 0;
    }

    private static int deep(int levels) {
        if (!levels) {
            return 0;
        }
        auto x = levels;
        code f = sub () { x = x + 1; };
        f();
        int rv = Probe::deep(levels - 1);
        return x == levels + 1 ? rv + 1 : -100000;
    }

    private static raise() {
        auto x = "1";
        code f = sub () { x += "x"; };
        f();
        throw "PROBE", x;
    }
}

const Kinds = ("locals", "frames", "block", "many", "exception");

#! assigns the variable of the frame once the frame is held
sub assign(code f, Counter held, Counter release, Counter done) {
    on_exit done.dec();
    # the frame continues in any case
    on_exit release.dec();
    if (held.waitForZero(Timeout)) {
        printf("ERROR: the frame was not held\n");
        return;
    }
    f();
}

#! a frame with a closure-bound variable that holds an object
sub frame_local(string kind, Counter held, Counter release, Counter done) {
    auto closure_stack_entry_var = new Probe(kind);
    code f = sub () { closure_stack_entry_var = 1; };
    background assign(f, held, release, done);
}

#! as frame_local(), left by an exception
sub frame_throw(string kind, Counter held, Counter release, Counter done) {
    auto closure_stack_entry_var = new Probe(kind);
    code f = sub () { closure_stack_entry_var = 1; };
    background assign(f, held, release, done);
    throw "FRAME-THROW", kind;
}

#! as frame_local(), with other closure-bound variables of the same frame declared before and after
sub frame_others(string kind, Counter held, Counter release, Counter done) {
    auto before = "before";
    auto closure_stack_entry_var = new Probe(kind);
    auto after = "after";
    code f = sub () { closure_stack_entry_var = 1; };
    code g = sub () { before += "+"; after += "+"; };
    g();
    background assign(f, held, release, done);
    on_exit {
        if (before != "before+") {
            ++destructor_errors;
        }
    }
}

#! as frame_local(), with a parameter as the variable
sub frame_param(auto closure_stack_entry_var, Counter held, Counter release, Counter done) {
    code f = sub () { closure_stack_entry_var = 1; };
    background assign(f, held, release, done);
}

#! as frame_local(), with the variable in a block of a loop
sub frame_block(string kind, Counter held, Counter release, Counter done) {
    foreach int i in (0, 1) {
        auto closure_stack_entry_var = i ? 1 : new Probe(kind);
        code f = sub () { closure_stack_entry_var = 1; };
        if (!i) {
            background assign(f, held, release, done);
        }
    }
}

#! calls the frame with its own closure-bound locals and returns if they still have their values
bool sub caller(string way, string kind) {
    Counter held(1);
    Counter release(1);
    Counter done(1);
    auto one = "one";
    auto two = (2, "two");
    code<auto()> g = auto sub () { return (one, two); };

    call_function("dbg_hold_closure_var_release", "closure_stack_entry_var", held, release);
    int before = destroyed{kind} ?? 0;
    destroyed_tid = 0;
    switch (way) {
        case "local": frame_local(kind, held, release, done); break;
        case "others": frame_others(kind, held, release, done); break;
        case "param": frame_param(new Probe(kind), held, release, done); break;
        case "block": frame_block(kind, held, release, done); break;
        case "throw":
            try {
                frame_throw(kind, held, release, done);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "FRAME-THROW" || ex.desc != kind) {
                    return False;
                }
            }
            break;
    }
    if (done.waitForZero(Timeout)) {
        printf("ERROR: no end of the assigning thread\n");
        return False;
    }
    # the frame deleted the object, in this thread
    if (destroyed{kind} != before + 1 || destroyed_tid != gettid()) {
        printf("ERROR: %s %s: destroyed: %d thread: %s\n", way, kind, destroyed{kind} - before,
            destroyed_tid == gettid() ? "this" : "other");
        return False;
    }
    one += "!";
    return one == "one!" && two == (2, "two") && g() == ("one!", (2, "two"));
}

#! calls the frame below a number of frames with a closure-bound local each, so that its entry has another place in
#! its block of the stack
bool sub place(int levels, string way, string kind) {
    if (!levels) {
        return caller(way, kind);
    }
    auto x = levels;
    code f = sub () { x = -x; };
    f();
    return place(levels - 1, way, kind) && x == -levels;
}

#! as place() with one closure-bound local more
bool sub place_odd(int levels, string way, string kind) {
    auto y = "y";
    code f = sub () { y += "y"; };
    f();
    return place(levels, way, kind) && y == "yy";
}

sub main() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        printf("no hold points in this build\n");
        return;
    }
    # the frames of calls
    foreach string way in ("local", "others", "param", "block", "throw") {
        foreach string kind in (Kinds) {
            int ok = 0;
            # every place in a block with one way, a few with the others
            int step = way == "local" && kind != "many" ? 1 : 11;
            for (int i = 0; i < Offsets; i += step) {
                ok += place(i, way, kind) ? 1 : 0;
                ok += place_odd(i, way, kind) ? 1 : 0;
            }
            printf("frame %s, destructor %s: %d\n", way, kind, ok);
        }
    }
    # each way to release an entry of the stack, at each edge of its blocks
    foreach hash<auto> way in (({"name": "uninstantiate", "how": 0}, {"name": "frame boundary", "how": 1},
            {"name": "stack", "how": 2})) {
        foreach string kind in (Kinds) {
            int ok = 0;
            foreach int below in ((0, 1, 2, 61, 62, 63, 64, 65, 126, 127, 128, 129)) {
                int before = destroyed{kind} ?? 0;
                int kept = call_function("dbg_closure_stack_release", auto sub () { return new Probe(kind); },
                    way.how, below);
                if (kept == below && destroyed{kind} == before + 1) {
                    ++ok;
                }
            }
            printf("release %s, destructor %s: %d\n", way.name, kind, ok);
        }
    }
    printf("errors in destructors: %d\n", destructor_errors);
}

main();
