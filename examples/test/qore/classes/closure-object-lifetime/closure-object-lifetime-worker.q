#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the last outside reference to an object is dropped while a closure or a method of the object runs (qore#10050): the
# object lives until the call has returned, in the first call of a call site as in the later ones.  Each line of the
# output gives the events of one call; closure-object-lifetime.qtest compares them in every execution mode

%modern

const Rounds = 5;

our list<string> events;

sub ev(string s) {
    events += s;
}

class T {
    private {
        *code mid;
        bool raise = False;
    }

    constructor(*code mid, bool raise = False) {
        self.mid = mid;
        self.raise = raise;
    }

    destructor() {
        ev("destroyed");
        if (raise) {
            throw "DESTRUCTOR", "raised in the destructor";
        }
    }

    private touch() {
        ev("touched");
    }

    # drops the last outside reference and then uses the object
    private auto body(auto v) {
        if (mid) {
            mid();
        }
        touch();
        return v;
    }

    method() {
        body(1);
    }

    auto methodArg(auto v) {
        return body(v);
    }

    code<nothing()> plain() {
        return sub () {
            body(1);
        };
    }

    code<auto(auto)> withArg() {
        return auto sub (auto v) {
            if (mid) {
                mid();
            }
            touch();
            return v;
        };
    }

    code<auto(auto)> withLocals() {
        int n = 1;
        string s = "captured";
        return auto sub (auto v) {
            string t = s + n;
            mid();
            touch();
            return (t, v);
        };
    }

    code<auto()> raising() {
        return auto sub () {
            mid();
            touch();
            throw "BODY", "raised in the closure";
        };
    }

    # called directly by the C++ code of sort()
    code<int(auto, auto)> comparator() {
        return int sub (auto a, auto b) {
            mid();
            touch();
            return a <=> b;
        };
    }

    # does not use the object: runs also after the object was deleted
    code<int()> unrelated() {
        return int sub () {
            return 7;
        };
    }

    code<auto()> selfValue() {
        return auto sub () {
            mid();
            return self.className();
        };
    }

    code<auto()> nested() {
        return auto sub () {
            code inner = sub () {
                mid();
                touch();
            };
            inner();
            touch();
            return NOTHING;
        };
    }

    code ref() {
        return \self.methodArg();
    }

    # the closure deletes its object
    code<nothing()> deleting(code del) {
        return sub () {
            del();
            touch();
        };
    }

    static code<auto(auto)> fromStatic(T o) {
        return auto sub (auto v) {
            o.method();
            return v;
        };
    }
}

class Arg {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        ev(name + " destroyed");
    }
}

sub caller(code c) {
    c();
}

auto sub caller_arg(code c, auto v) {
    return c(v);
}

auto sub run_kind(string kind) {
    *T o;
    code drop = sub () {
        remove o;
        ev("dropped");
    };
    o = new T(drop, kind == "destructor raises");
    switch (kind) {
        case "closure": {
            code c = o.plain();
            c();
            return NOTHING;
        }
        case "closure in a function": {
            caller(o.plain());
            return NOTHING;
        }
        case "closure with an argument": {
            code c = o.withArg();
            return c("arg");
        }
        case "closure with an object argument": {
            code c = o.withArg();
            return c(new Arg("argument")).className();
        }
        case "closure with an argument in a function":
            return caller_arg(o.withArg(), 5);
        case "closure with captured variables": {
            code c = o.withLocals();
            return c(2);
        }
        case "closure that raises": {
            code c = o.raising();
            return c();
        }
        case "destructor raises": {
            code c = o.withArg();
            return c("lost");
        }
        case "closure that gives self's class": {
            code c = o.selfValue();
            return c();
        }
        case "nested closures": {
            code c = o.nested();
            return c();
        }
        case "hash member": {
            hash<auto> h = {"c": o.withArg()};
            return h.c(3);
        }
        case "list element": {
            list<auto> l = (o.withArg(),);
            return l[0](4);
        }
        case "call_function":
            return call_function(o.withArg(), 6);
        case "call_function_args":
            return call_function_args(o.withArg(), (7,));
        case "map": {
            code c = o.withArg();
            return map c($1), (1,);
        }
        case "sort": {
            code c = o.withArg();
            return sort((2, 1), int sub (auto a, auto b) { c(0); return a <=> b; });
        }
        case "called by builtin code": {
            return sort((2, 1), o.comparator());
        }
        case "background": {
            Queue q();
            code c = o.withArg();
            background sub () {
                try {
                    q.push(c("bg"));
                } catch (hash<ExceptionInfo> ex) {
                    q.push(ex.err);
                }
            }();
            return q.get(20s);
        }
        case "method reference": {
            code c = o.ref();
            return c(8);
        }
        case "method": {
            o.method();
            return NOTHING;
        }
        case "method with an argument":
            return o.methodArg(9);
        case "closure of a static method": {
            code c = T::fromStatic(o);
            return c(10);
        }
        case "bound call": {
            code c = SandboxManager::bindCall(o.withArg());
            return c(11);
        }
        case "deleted by the closure": {
            code c = o.deleting(sub () { delete o; ev("deleted"); });
            c();
            return NOTHING;
        }
        case "called after the deletion": {
            code c = o.unrelated();
            code p = o.plain();
            delete o;
            int rv = c();
            try {
                p();
            } catch (hash<ExceptionInfo> ex) {
                ev(ex.err);
            }
            return rv;
        }
    }
    throw "KIND", kind;
}

const Kinds = (
    "closure", "closure in a function", "closure with an argument", "closure with an object argument",
    "closure with an argument in a function", "closure with captured variables", "closure that raises",
    "destructor raises",
    "closure that gives self's class", "nested closures", "hash member", "list element", "call_function",
    "call_function_args", "map", "sort", "called by builtin code", "background", "method reference", "method",
    "method with an argument", "closure of a static method", "bound call", "deleted by the closure",
    "called after the deletion",
);

foreach string kind in (Kinds) {
    for (int i = 0; i < Rounds; ++i) {
        events = ();
        string res;
        try {
            res = sprintf("%y", run_kind(kind));
        } catch (hash<ExceptionInfo> ex) {
            res = ex.err;
        }
        printf("%s: %s | %s\n", kind, (foldl $1 + ", " + $2, events) ?? "", res);
    }
}

# a closure called many times in one loop, which is compiled while it runs; the last outside reference is dropped in
# the last call
auto sub loop() {
    int i = 0;
    *T o;
    o = new T(sub () {
        if (i == 1998) {
            remove o;
            ev("dropped");
        }
    });
    code c = o.withArg();
    events = ();
    int n = 0;
    for (; i < 1999; ++i) {
        n += c(1);
    }
    return (events.size(), n, extract events, -3);
}
printf("loop: %y\n", loop());
