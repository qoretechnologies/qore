#!/usr/bin/env qore
# destructors that run at the end of a Program read its constants (qore#8590); see
# ../constant-teardown-destructors.qtest
%modern
%requires Util

string sub make_name(string what) {
    return what + "-" + (tmp_location() ? "ok" : "none");
}

# the values of these constants are made at run time, so the code refers to the constant rather than to its value
const TopName = make_name("top");

namespace Store {
    const Name = make_name("ns");

    # a namespace variable whose destructor reads a namespace constant; set below
    our Reporter Var;

    string sub name() {
        return Name;
    }
}

class Ledger {
    public {
        const Path = sprintf("%s/ledger-%s", tmp_location(), make_name("class"));
    }

    static string path() {
        return Path;
    }
}

class Reporter {
    private {
        string what;
        code get;
    }

    constructor(string what, code get) {
        self.what = what;
        self.get = get;
    }

    destructor() {
        string v = get();
        printf("%s: %s\n", what, v.equalPartial(tmp_location()) || v =~ /-ok$/ ? "ok" : "wrong: " + v);
    }
}

# an object whose destructor reads a constant when the constants' values are released: the entries of the constants
# exist then, though the constant that it reads may have no value any more (qore#8590)
class LateReader {
    private {
        string what;
    }

    constructor(string what) {
        self.what = what;
        # the code that reads the constant runs once before the teardown: code compiled ahead of time resolves a
        # constant reference by name when it first runs, which fails once the constants are released
        read();
    }

    destructor() {
        *string v = read();
        printf("%s: %s\n", what, !exists v || v.equalPartial(tmp_location()) ? "ok" : "wrong: " + v);
    }

    # the constant itself, as the method returning it requires a string
    private *string read() {
        return Ledger::Path;
    }
}

# an object whose destructor is the first code to read constants, when the constants' values are released: code
# compiled ahead of time resolves a constant reference by name when it first runs, and finds the same entry as the
# other execution modes then (qore#8590); the output is the same in every mode
class FirstReader {
    destructor() {
        printf("first read: class constant %s, namespace constant %s, top-level constant %s, literal %y\n",
            exists Ledger::Path ? "set" : "released", exists Store::Name ? "set" : "released",
            exists TopName ? "set" : "released", Literal);
    }
}

# a constant with a value made at parse time
const Literal = (1, "two");

# a constant's list whose object a global variable holds too, through the same list
const ProbeList = (new Probe("list"),);
# a constant's closure bound to an object that a class static variable holds
const Bound = make_bound();
# a constant's closure whose captured variable a closure held by a global variable shares
const SharedCapture = make_shared_capture();

# returns a closure that holds an object whose destructor reads a constant when the constants' values are released
code sub make_closure() {
    LateReader r("constant closure");
    return string sub () { return r ? "held" : "none"; };
}

# an object that the variables below hold through a constant's value; a destructor of a top-level local uses it
class Probe {
    private {
        string what;
    }

    constructor(string what) {
        self.what = what;
    }

    string name() {
        return what;
    }

    # returns a closure bound to this object, which it holds with a weak reference
    code getClosure() {
        return string sub () { return what; };
    }
}

# prints what a check returns when the object is destroyed: a top-level local, released before the constants
class Checker {
    private {
        string what;
        code check;
    }

    constructor(string what, code check) {
        self.what = what;
        self.check = check;
    }

    destructor() {
        string r;
        try {
            r = check();
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        printf("%s: %s\n", what, r);
    }
}

class Shared {
    public {
        # holds the object that a constant's closure is bound to
        static *Probe Receiver;
    }
}

# holds a closure that shares a captured variable with a constant's closure
our *code SharedGet;

# returns a closure bound to an object that a class static variable holds
code sub make_bound() {
    Shared::Receiver = new Probe("receiver");
    return Shared::Receiver.getClosure();
}

# returns a closure whose captured variable a closure held by a global variable shares
code sub make_shared_capture() {
    Probe p("captured");
    SharedGet = string sub () { return p.name(); };
    return string sub () { return p.name(); };
}

# returns a builtin object holding an object whose destructor reads a constant: the objects in the queue are not seen
# before the constants are released
Queue sub make_queue() {
    Queue q();
    q.push(new LateReader("constant queue"));
    q.push(new FirstReader());
    return q;
}

class Holder {
    public {
        # a class static variable whose destructor reads a class constant
        static Reporter Static = new Reporter("class static", \Ledger::path());
        # a constant that holds an object whose destructor reads constants (#6791)
        const Held = new Reporter("constant object", string sub () { return Ledger::path() + TopName; });
        # a constant that is the only holder of an object: it is destroyed when the constants' values are released,
        # after the variables (qore#8590)
        const Sole = new Reporter("sole constant object", string sub () {
            return exists Global ? "wrong: before the variables" : "after the variables-ok";
        });
        # a constant holding a closure that holds an object whose destructor reads a constant
        const Closure = make_closure();
        # a constant holding a builtin object, also held by a global variable, that holds an object whose destructor
        # reads a constant
        const Q = make_queue();
    }
}

Store::Var = new Reporter("namespace variable", \Store::name());

# a global variable whose destructor reads a top-level constant
our Reporter Global = new Reporter("global", string sub () { return TopName; });

# an object in a list of a global
our list<Reporter> Globals = (new Reporter("global list", \Store::name()),);

# keeps the constant object alive beyond the constant
our Reporter HeldRef = Holder::Held;

# the queue is held by the constant and by this variable, so it is released with the constants' values
our Queue QueueRef = Holder::Q;

# holds the constant's list, and so its object
our list<Probe> ProbeListRef = ProbeList;

# the closures are called once: code compiled ahead of time can make a constant's value when it is first read
Bound();
SharedCapture();

# top-level locals whose destructors use objects that variables hold through constants' values: they are released
# before the global and static variables, which still hold the objects then (qore#8590)
Checker c_list("constant list held by a global", string sub () { return ProbeListRef[0].name(); });
Checker c_recv("closure receiver held by a static", string sub () { return Shared::Receiver.name(); });
Checker c_cvv("captured variable shared with a global's closure", string sub () { return SharedGet(); });

# a child Program, deleted here, whose global's destructor reads its constants
{
    Program p(PO_MODERN);
    p.parse("
%requires Util
string sub make() { return tmp_location() ? \"child-ok\" : \"none\"; }
const C = make();
class R { destructor() { printf(\"child global: %s\\n\", C =~ /-ok$/ ? \"ok\" : \"wrong\"); } }
our R r = new R();
", "child");
    p.run();
}

# a top-level local variable whose destructor reads a class constant: qore#8590's reproduction
Reporter f("top-level local", \Ledger::path());
