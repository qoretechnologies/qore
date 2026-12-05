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

class Holder {
    public {
        # a class static variable whose destructor reads a class constant
        static Reporter Static = new Reporter("class static", \Ledger::path());
        # a constant that holds an object whose destructor reads constants (#6791)
        const Held = new Reporter("constant object", string sub () { return Ledger::path() + TopName; });
    }
}

Store::Var = new Reporter("namespace variable", \Store::name());

# a global variable whose destructor reads a top-level constant
our Reporter Global = new Reporter("global", string sub () { return TopName; });

# an object in a list of a global
our list<Reporter> Globals = (new Reporter("global list", \Store::name()),);

# keeps the constant object alive beyond the constant
our Reporter HeldRef = Holder::Held;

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
