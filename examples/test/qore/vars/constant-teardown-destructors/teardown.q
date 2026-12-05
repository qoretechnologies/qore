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

# returns a closure that holds an object whose destructor reads a constant
code sub make_closure() {
    Reporter r("constant closure", \Ledger::path());
    return string sub () { return r ? "held" : "none"; };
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
        # a constant that is the only holder of an object whose destructor reads constants
        # its destructor runs before the variables are released
        const Sole = new Reporter("sole constant object", string sub () {
            return exists Global ? Ledger::path() + TopName : "the variables were released";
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
