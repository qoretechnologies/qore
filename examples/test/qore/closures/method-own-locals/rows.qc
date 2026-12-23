# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the rows of method-own-locals.qtest, included by a program (rows.q) and by a module that the test makes: code of each
# kind has locals that a closure created in it captures, and the closure enters the same code again; every call must
# keep its own locals, and the closure its captured variables

#! collects the wrong values by row
class OwnLocals {
    public {
        static hash<string, int> rows();
        static hash<string, string> wrong();
        static Mutex lck();
    }

    #! \a got must be \a want
    static check(string row, auto want, auto got) {
        AutoLock al(lck);
        rows{row} = (rows{row} ?? 0) + 1;
        if (want !== got && !wrong{row}) {
            wrong{row} = sprintf("want %y got %y", want, got);
        }
    }

    static string value(string row, int n) {
        return sprintf("%s-%d-a value that needs a node", row, n);
    }
}

#! what every row does: \a v and \a l are captured locals of the calling code, changed by the closure
class OwnFrame {
    #! the checks of the calling code after its closure has run
    static after(string row, int n, string v, list<int> l, int count) {
        OwnLocals::check(row, OwnLocals::value(row, n) + "+", v);
        OwnLocals::check(row, (n, n + 1), l);
        OwnLocals::check(row, 1, count);
    }
}

class OwnMethods {
    public { int number = 0; }

    #! a call of a method of the own object
    selfCall(int n) {
        string v = OwnLocals::value("self call", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { selfCall(n - 1); }
            OwnLocals::check("self call", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("self call", n, v, l, count);
    }

    #! a call through self
    selfDotCall(int n) {
        string v = OwnLocals::value("self.method()", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { self.selfDotCall(n - 1); }
            OwnLocals::check("self.method()", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("self.method()", n, v, l, count);
    }

    #! a call of a method of another object
    objectCall(int n) {
        string v = OwnLocals::value("another object", n); list<int> l = (n,); int count = 0;
        OwnMethods other();
        code c = sub () {
            string before = v;
            if (n > 1) { other.objectCall(n - 1); }
            OwnLocals::check("another object", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("another object", n, v, l, count);
    }

    #! a static method
    static staticCall(int n) {
        string v = OwnLocals::value("static method", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { OwnMethods::staticCall(n - 1); }
            OwnLocals::check("static method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("static method", n, v, l, count);
    }

    #! a private:internal method
    private:internal internalCall(int n) {
        string v = OwnLocals::value("private:internal method", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { internalCall(n - 1); }
            OwnLocals::check("private:internal method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("private:internal method", n, v, l, count);
    }

    publicInternal() { internalCall(3); }

    #! a method that returns a value of a native type
    int intCall(int n) {
        string v = OwnLocals::value("int method", n); list<int> l = (n,); int count = 0; int sum = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { sum = intCall(n - 1); }
            OwnLocals::check("int method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("int method", n, v, l, count);
        return sum + n;
    }

    #! a synchronized method
    synchronized syncCall(int n) {
        string v = OwnLocals::value("synchronized method", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { syncCall(n - 1); }
            OwnLocals::check("synchronized method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("synchronized method", n, v, l, count);
    }

    #! references to the method, to that of another object and to the static method
    referenceCall(int n, int kind) {
        string v = OwnLocals::value("method reference", n); list<int> l = (n,); int count = 0;
        OwnMethods other();
        code c = sub () {
            string before = v;
            if (n > 1) {
                code f = kind == 1 ? \other.referenceCall() : \self.referenceCall();
                f(n - 1, kind);
            }
            OwnLocals::check("method reference", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("method reference", n, v, l, count);
    }

    #! calls by name
    namedCall(int n) {
        string v = OwnLocals::value("call by name", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { call_object_method(self, "namedCall", n - 1); }
            OwnLocals::check("call by name", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("call by name", n, v, l, count);
    }

    #! a method called by the map operator
    int mapCall(int n) {
        string v = OwnLocals::value("map", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { list<int> r = map mapCall($1), (n - 1,); OwnLocals::check("map", (n - 1,), r); }
            OwnLocals::check("map", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("map", n, v, l, count);
        return n;
    }

    #! a method that builtin code calls to compare
    int compareCall(int a, int b) {
        int n = min(a, b);
        string v = OwnLocals::value("sort", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { sort((n - 1, n + 10), \self.compareCall()); }
            OwnLocals::check("sort", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("sort", n, v, l, count);
        return a <=> b;
    }

    #! a call in on_exit, on_success and on_error
    handlerCall(int n) {
        string v = OwnLocals::value("block exit handler", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            {
                on_exit if (n > 1) { handlerCall(n - 1); }
                on_success if (n > 1) { handlerCall(n - 1); }
            }
            try {
                on_error if (n > 1) { handlerCall(n - 1); }
                throw "OWN-LOCALS";
            } catch (hash<ExceptionInfo> ex) {
                OwnLocals::check("block exit handler", "OWN-LOCALS", ex.err);
            }
            OwnLocals::check("block exit handler", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("block exit handler", n, v, l, count);
    }

    #! an exception of the inner call: the closure has its captured variables again where it is handled
    exceptionCall(int n) {
        string v = OwnLocals::value("exception", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) {
                try {
                    exceptionCall(n - 1);
                } catch (hash<ExceptionInfo> ex) {
                    OwnLocals::check("exception", OwnLocals::value("exception", n - 1), ex.desc);
                    OwnLocals::check("exception", before, v);
                }
            }
            OwnLocals::check("exception", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("exception", n, v, l, count);
        if (n < 3) {
            code t = sub () { throw "OWN-LOCALS", v.substr(0, -1); };
            t();
        }
    }

    #! recursion through two methods, over a second one with and without a closure of its own
    firstCall(int n) {
        string v = OwnLocals::value("two methods", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { directCall(n - 1); secondCall(n - 1); }
            OwnLocals::check("two methods", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("two methods", n, v, l, count);
    }

    directCall(int n) { firstCall(n); }

    secondCall(int n) {
        string v = OwnLocals::value("two methods", n + 100);
        code c = sub () { firstCall(n); v += "+"; };
        c();
        OwnLocals::check("two methods", OwnLocals::value("two methods", n + 100) + "+", v);
    }

    #! closures in closures, each with a captured local of its own
    nestedCall(int n) {
        string v = OwnLocals::value("nested closures", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string v1 = v + "1";
            code c1 = sub () {
                string v2 = v1 + "2";
                code c2 = sub () {
                    if (n > 1) { nestedCall(n - 1); }
                    OwnLocals::check("nested closures", OwnLocals::value("nested closures", n) + "12", v2);
                    v2 += "+"; push l, n + 1;
                };
                c2();
                OwnLocals::check("nested closures", v1 + "2+", v2);
                v1 += "+"; ++count;
            };
            c1();
            OwnLocals::check("nested closures", v + "1+", v1);
            v += "+";
        };
        c();
        OwnFrame::after("nested closures", n, v, l, count);
    }

    #! the closure is called by another method
    each(code c) { c(); }

    helperCall(int n) {
        string v = OwnLocals::value("closure given to a method", n); list<int> l = (n,); int count = 0;
        each(sub () {
            string before = v;
            if (n > 1) { helperCall(n - 1); }
            OwnLocals::check("closure given to a method", before, v);
            v += "+"; push l, n + 1; ++count;
        });
        OwnFrame::after("closure given to a method", n, v, l, count);
    }

    #! captured parameters
    parameterCall(int n, string v, *list<int> l) {
        l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { parameterCall(n - 1, OwnLocals::value("parameters", n - 1)); }
            OwnLocals::check("parameters", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("parameters", n, v, l, count);
    }

    #! the call is made with background, and the closure waits for it with a captured object
    backgroundCall(int n) {
        string v = OwnLocals::value("background", n); list<int> l = (n,); int count = 0;
        # with the counter of another call, the wait would not end by itself
        Counter done(1);
        code c = sub () {
            string before = v;
            if (n > 1) {
                background sub () { on_exit done.dec(); backgroundCall(n - 1); }();
            } else {
                done.dec();
            }
            OwnLocals::check("background", 0, done.waitForZero(10s));
            OwnLocals::check("background", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("background", n, v, l, count);
    }

    #! a captured object that the closure waits for
    waitCall(int n) {
        string v = OwnLocals::value("captured Counter", n); list<int> l = (n,); int count = 0;
        Counter done(1);
        code c = sub () {
            string before = v;
            if (n > 1) { waitCall(n - 1); }
            done.dec();
            OwnLocals::check("captured Counter", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnLocals::check("captured Counter", 0, done.waitForZero(10s));
        OwnFrame::after("captured Counter", n, v, l, count);
    }

    #! the inner call ends with thread_exit
    exitCall(int n) {
        string v = OwnLocals::value("thread_exit", n); list<int> l = (n,); int count = 0;
        Counter done(1);
        code c = sub () {
            string before = v;
            if (n > 1) {
                background sub () {
                    on_exit done.dec();
                    code f = sub () { exitCall(n - 1); thread_exit; };
                    f();
                }();
            } else {
                done.dec();
            }
            OwnLocals::check("thread_exit", 0, done.waitForZero(10s));
            OwnLocals::check("thread_exit", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("thread_exit", n, v, l, count);
    }

    #! the inner call is canceled
    cancelCall(int n, *CancellationScope outer) {
        string v = OwnLocals::value("canceled call", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) {
                try {
                    CancellationScope scope();
                    cancelCall(n - 1, scope);
                    OwnLocals::check("canceled call", "canceled", "not canceled");
                } catch (hash<ExceptionInfo> ex) {
                    OwnLocals::check("canceled call", "THREAD-CANCELLED", ex.err);
                    OwnLocals::check("canceled call", before, v);
                }
            }
            OwnLocals::check("canceled call", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("canceled call", n, v, l, count);
        if (outer) {
            outer.cancel("OWN-LOCALS");
            usleep(1);
        }
    }
}

#! a method called through an abstract base class
class OwnAbstract {
    abstract dispatch(int n);
}

class OwnDerived inherits OwnAbstract {
    dispatch(int n) {
        string v = OwnLocals::value("abstract method", n); list<int> l = (n,); int count = 0;
        OwnAbstract other = new OwnDerived();
        code c = sub () {
            string before = v;
            if (n > 1) { other.dispatch(n - 1); }
            OwnLocals::check("abstract method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("abstract method", n, v, l, count);
    }
}

#! a method of a base class called over the method that replaces it
class OwnBase {
    baseCall(int n) {
        string v = OwnLocals::value("base class method", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { again(n - 1); }
            OwnLocals::check("base class method", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("base class method", n, v, l, count);
    }
    again(int n) { baseCall(n); }
}

class OwnOverride inherits OwnBase {
    baseCall(int n) { OwnBase::baseCall(n); }
    again(int n) { OwnBase::baseCall(n); }
}

class OwnConstructor {
    constructor(int n) {
        string v = OwnLocals::value("constructor", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { new OwnConstructor(n - 1); }
            OwnLocals::check("constructor", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("constructor", n, v, l, count);
    }
}

#! a constructor whose argument is converted, and one that calls its base class constructor with a closure
class OwnBaseConstructor {
    constructor(softint n, code<string()> arg) {
        string v = OwnLocals::value("base class constructor", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { new OwnDerivedConstructor((n - 1).toString()); }
            OwnLocals::check("base class constructor", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("base class constructor", n, v, l, count);
        OwnLocals::check("base class constructor", "argument " + n, arg());
    }
}

class OwnDerivedConstructor inherits OwnBaseConstructor {
    constructor(string n) : OwnBaseConstructor(n, string sub () { return "argument " + n; }) {
        string v = OwnLocals::value("base class constructor", n.toInt() + 100);
        code c = sub () { v += "+"; };
        c();
        OwnLocals::check("base class constructor", OwnLocals::value("base class constructor", n.toInt() + 100) + "+",
            v);
    }
}

class OwnCopy {
    public { int n; }
    constructor(int i) { n = i; }
    copy(OwnCopy old) {
        n = old.n - 1;
        string v = OwnLocals::value("copy()", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { self.copy(); }
            OwnLocals::check("copy()", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("copy()", n, v, l, count);
    }
}

class OwnDestructor {
    public { int n; }
    constructor(int i) { n = i; }
    destructor() {
        string v = OwnLocals::value("destructor", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { OwnDestructor o(n - 1); delete o; }
            OwnLocals::check("destructor", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("destructor", n, v, l, count);
    }
}

#! members and methods that do not exist
class OwnGate {
    auto memberGate(string name) {
        int n = name.substr(1).toInt();
        string v = OwnLocals::value("memberGate()", n); list<int> l = (n,); int count = 0;
        OwnGate other();
        code c = sub () {
            string before = v;
            if (n > 1) { OwnLocals::check("memberGate()", n - 1, other.("m" + (n - 1))); }
            OwnLocals::check("memberGate()", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("memberGate()", n, v, l, count);
        return n;
    }
    auto methodGate(string name, int n) {
        string v = OwnLocals::value("methodGate()", n); list<int> l = (n,); int count = 0;
        OwnGate other();
        code c = sub () {
            string before = v;
            if (n > 1) { OwnLocals::check("methodGate()", n - 1, other.noSuchMethod(n - 1)); }
            OwnLocals::check("methodGate()", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("methodGate()", n, v, l, count);
        return n;
    }
}

#! an iterator that the map operator drives
class OwnIterator inherits AbstractIterator {
    private { int n; bool on = False; }
    constructor(int i) { n = i; }
    bool next() {
        string v = OwnLocals::value("iterator", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1 && !on) { OwnLocals::check("iterator", (n - 1,), (map $1, new OwnIterator(n - 1))); }
            OwnLocals::check("iterator", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("iterator", n, v, l, count);
        return on = !on;
    }
    bool valid() { return on; }
    auto getValue() { return n; }
}

class OwnGeneric<T> {
    genericCall(int n, T value) {
        T v = value; list<int> l = (n,); int count = 0;
        code c = sub () {
            if (n > 1) { genericCall(n - 1, value); }
            OwnLocals::check("generic class", value, v);
            push l, n + 1; ++count;
        };
        c();
        OwnLocals::check("generic class", (n, n + 1), l);
        OwnLocals::check("generic class", 1, count);
    }
}

#! default arguments and the initialization of members that run the code again
class OwnDefault {
    public { int level; int made = make(); static int remaining = 0; }
    constructor(int n = OwnDefault::take()) { level = n; }
    static int take() { return remaining; }
    int make() {
        int n = remaining;
        string v = OwnLocals::value("member initialization", n); list<int> l = (n,); int count = 0;
        code c = sub () {
            string before = v;
            if (n > 1) { --remaining; OwnDefault d(); OwnLocals::check("member initialization", n - 1, d.level); }
            OwnLocals::check("member initialization", before, v);
            v += "+"; push l, n + 1; ++count;
        };
        c();
        OwnFrame::after("member initialization", n, v, l, count);
        remaining = n;
        return n;
    }
}

#! plain functions
sub own_function(int n) {
    string v = OwnLocals::value("function", n); list<int> l = (n,); int count = 0;
    code c = sub () {
        string before = v;
        if (n > 1) { own_function(n - 1); }
        OwnLocals::check("function", before, v);
        v += "+"; push l, n + 1; ++count;
    };
    c();
    OwnFrame::after("function", n, v, l, count);
}

#! functions whose compiled code can be entered without the runtime: native values only, and a reference parameter
int sub own_int_function(int n) {
    int v = n * 10; int count = 0; int sum = 0;
    code c = sub () {
        int before = v;
        if (n > 1) { sum = own_int_function(n - 1); }
        OwnLocals::check("function of int", before, v);
        ++v; ++count;
    };
    c();
    OwnLocals::check("function of int", n * 10 + 1, v);
    OwnLocals::check("function of int", 1, count);
    return sum + n;
}

sub own_reference_function(int n, reference<int> total) {
    string v = OwnLocals::value("function with a reference", n); list<int> l = (n,); int count = 0;
    code c = int sub (int add) {
        string before = v;
        int mine = add;
        if (n > 1) { own_reference_function(n - 1, \mine); }
        OwnLocals::check("function with a reference", before, v);
        v += "+"; push l, n + 1; ++count;
        return mine;
    };
    total += n + c(0);
    OwnFrame::after("function with a reference", n, v, l, count);
}

#! a closure that is kept and called again before the first call has ended
/** The calls wait for each other at fixed points: both have set their locals before either reads them */
class OwnKept {
    public { *code kept; }
    private { Queue first(); Queue second(); }

    start(int who, *Queue mine, *Queue other) {
        string v = OwnLocals::value("kept closure", who); list<int> l = (who,);
        code c = sub (int w, Queue q1, Queue q2) {
            start(w, q1, q2);
            v += "+";
        };
        if (!mine) {
            kept = c;
            return;
        }
        # both calls have their values now
        other.push(True);
        mine.get(30s);
        push l, who + 1;
        other.push(True);
        mine.get(30s);
        OwnLocals::check("kept closure", OwnLocals::value("kept closure", who), v);
        OwnLocals::check("kept closure", (who, who + 1), l);
    }

    run() {
        start(0);
        Counter done(2);
        background sub () { on_exit done.dec(); kept(1, first, second); }();
        background sub () { on_exit done.dec(); kept(2, second, first); }();
        done.waitForZero();
    }
}

#! runs a row; an exception is the row's failure and does not stop the others
sub own_row(string row, code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        OwnLocals::check(row, "no exception", ex.err + ": " + ex.desc);
    }
}

#! runs every row \a rounds times; returns a line for each row
list<string> sub own_locals_rows(int rounds) {
    OwnMethods o();
    OwnGate gate();
    OwnGeneric<string> gs();
    OwnGeneric<int> gi();
    for (int i = 0; i < rounds; ++i) {
        own_row("self call", sub () { o.selfCall(3); });
        own_row("self.method()", sub () { o.selfDotCall(3); });
        own_row("another object", sub () { o.objectCall(3); });
        own_row("static method", sub () { OwnMethods::staticCall(3); });
        own_row("private:internal method", sub () { o.publicInternal(); });
        own_row("int method", sub () { OwnLocals::check("int method", 6, o.intCall(3)); });
        own_row("synchronized method", sub () { o.syncCall(3); });
        own_row("method reference", sub () { o.referenceCall(3, 0); o.referenceCall(3, 1); });
        own_row("call by name", sub () { o.namedCall(3); });
        own_row("map", sub () { o.mapCall(3); });
        own_row("sort", sub () { sort((3, 13), \o.compareCall()); });
        own_row("block exit handler", sub () { o.handlerCall(3); });
        own_row("exception", sub () { o.exceptionCall(3); });
        own_row("two methods", sub () { o.firstCall(3); });
        own_row("nested closures", sub () { o.nestedCall(3); });
        own_row("closure given to a method", sub () { o.helperCall(3); });
        own_row("parameters", sub () { o.parameterCall(3, OwnLocals::value("parameters", 3)); });
        own_row("background", sub () { o.backgroundCall(3); });
        own_row("captured Counter", sub () { o.waitCall(3); });
        own_row("thread_exit", sub () { o.exitCall(3); });
        own_row("canceled call", sub () { o.cancelCall(3); });
        own_row("abstract method", sub () { new OwnDerived().dispatch(3); });
        own_row("base class method", sub () { new OwnOverride().baseCall(3); });
        own_row("constructor", sub () { new OwnConstructor(3); });
        own_row("base class constructor", sub () { new OwnDerivedConstructor("3"); });
        own_row("copy()", sub () { OwnCopy copied(4); copied.copy(); });
        own_row("destructor", sub () { OwnDestructor destroyed(3); delete destroyed; });
        own_row("memberGate()", sub () { OwnLocals::check("memberGate()", 3, gate.m3); });
        own_row("methodGate()", sub () { OwnLocals::check("methodGate()", 3, gate.noSuchMethod(3)); });
        own_row("iterator", sub () { OwnLocals::check("iterator", (3,), (map $1, new OwnIterator(3))); });
        own_row("generic class", sub () {
            gs.genericCall(3, "a value that needs a node");
            gi.genericCall(3, 7);
        });
        own_row("member initialization", sub () { OwnDefault::remaining = 3; new OwnDefault(); });
        own_row("function", sub () { own_function(3); });
        own_row("function of int", sub () { OwnLocals::check("function of int", 6, own_int_function(3)); });
        own_row("function with a reference", sub () {
            int total = 0;
            own_reference_function(3, \total);
            OwnLocals::check("function with a reference", 6, total);
        });
        own_row("kept closure", sub () { new OwnKept().run(); });
    }
    list<string> rv();
    foreach string row in (keys OwnLocals::rows) {
        push rv, sprintf("%s: %s", row, OwnLocals::wrong{row} ?? "right");
    }
    return rv;
}
