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

# objects that only constants hold, directly, in a list, and through a closure and another such object
const Viewer = new GlobalViewer("constant-only object");
const ViewerList = (new GlobalViewer("constant-only object in a list"),);
const PairClosure = make_pair_closure();
const PairOuter = PairClosure();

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
        # read and assigned by the destructors of the objects that only constants hold
        static string Note = "static-set";
    }
}

# read and assigned by the destructors of the objects that only constants hold
our int Counter = 1;

# an object whose destructor reads and assigns a global and a class static variable: when only constants hold it, it
# is destroyed before the variables are released, so it sees their values, and the assignments are legal (qore#8590)
class GlobalViewer {
    private {
        string what;
        *GlobalViewer held;
    }

    constructor(string what, *GlobalViewer held) {
        self.what = what;
        self.held = held;
    }

    destructor() {
        string r = sprintf("global %s, static %s", Counter == 1 ? "set" : "wrong: " + Counter,
            Shared::Note == "static-set" ? "set" : "wrong: " + Shared::Note);
        Counter = 1;
        Shared::Note = "static-set";
        printf("%s: %s, assigned\n", what, r);
    }
}

# returns a closure that holds an object and returns a new object holding it: the first object is held by the
# closure, which a constant holds, and by the second one, which only a constant holds; it is found to be held only by
# the constants once the second one has been deleted
code sub make_pair_closure() {
    GlobalViewer inner("constant-only object held by another one");
    return GlobalViewer sub () { return new GlobalViewer("constant-only object holding another one", inner); };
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
        # a constant that is the only holder of an object: it is destroyed before the variables are released, as
        # when the constants were released first (qore#8590)
        const Sole = new Reporter("sole constant object", string sub () {
            return exists Global ? "before the variables-ok" : "wrong: after the variables";
        });
        # a constant holding a closure that holds an object whose destructor reads a constant
        const Closure = make_closure();
        # a constant holding a builtin object, also held by a global variable, that holds an object whose destructor
        # reads a constant
        const Q = make_queue();
    }
}

# objects that only constants hold, the first of which hands the other two to a global's object in its destructor:
# they are held by the global then, and are not deleted with the first one (qore#8590)
const HandA = new Hand(True);
const HandB = new Hand(False);
const HandQ = new Queue();

# an object whose destructor hands two objects that only constants hold to a global's object, if it is the first one
class Hand {
    private {
        bool first;
    }

    constructor(bool first) {
        self.first = first;
    }

    destructor() {
        if (first) {
            Keeper.held = (HandB, HandQ);
        }
    }

    string name() {
        return "hand";
    }
}

# a global's object that reports the objects handed to it when it is destroyed
class HandKeeper {
    public {
        list<auto> held;
    }

    destructor() {
        string r;
        try {
            r = sprintf("%s, queue size %d", held[0].name(), held[1].size());
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        printf("objects handed to a global: %s\n", r);
    }
}

our HandKeeper Keeper = new HandKeeper();

# an object in a constant's list held by another constant's list, which a global's object holds: the edge from the
# outer list is visited after the one to the object, so the propagation runs more than one pass (qore#8590)
const NestedInner = (new Probe("nested"),);
const NestedOuter = (NestedInner,);

# a global's object that reads the object in the nested lists when it is destroyed
class NestedReader {
    private {
        list<auto> l;
    }

    constructor(list<auto> l) {
        self.l = l;
    }

    destructor() {
        string r;
        try {
            r = l[0][0].name();
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        printf("object in nested lists held by a global: %s\n", r);
    }
}

our NestedReader Nested = new NestedReader(NestedOuter);

# an object that only a constant's list holds, which a pseudo-method call reference held by another constant holds
# too: the reference is visited, so the object is destroyed before the variables (qore#8792)
const SizeList = (new GlobalViewer("constant-only object in a pseudo-method reference's list"),);
const SizeRef = \SizeList.size();

# an object that only a captured variable of a constant's closure holds, which the destructor of an object that only
# a constant holds moves to a global's object: it is not deleted with the other (qore#8792)
const Mover = new MoveHand();
const Take = make_take();

class Moved {
    string name() {
        return "moved";
    }
}

# moves the object out of the closure's captured variable to a global's object in its destructor
class MoveHand {
    destructor() {
        MoveKeeper.held = Take();
    }
}

# a global's object that reports the object moved to it when it is destroyed
class MoveKeeperClass {
    public {
        *Moved held;
    }

    destructor() {
        string r;
        try {
            r = held.name();
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        printf("object moved out of a captured variable to a global: %s\n", r);
    }
}

our MoveKeeperClass MoveKeeper = new MoveKeeperClass();

# returns a closure that removes the object from its captured variable and returns it
code sub make_take() {
    *Moved m = new Moved();
    return *Moved sub () { return remove m; };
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
bool viewers = exists Viewer && exists ViewerList && exists PairOuter;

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

# Thread data is released after constant values. The first call of this destructor must still resolve
# stderr and the module constant, and find the released entries of the script (#9826).
enum ThreadMarker { Last = 42 }

# A module reference can read the module's value or the released copy in this Program. Compare the
# first lookup during teardown with a reference used while the Program was running.
auto sub module_value() {
    return StorageAbbr.k;
}

class ThreadReader {
    private {
        static *string Value = "static";
    }

    destructor() {
        printf("thread data: stderr %s, top %s, class %s, module %s, enum %d, static %s\n",
            exists stderr ? "set" : "missing", exists TopName ? "set" : "released",
            exists Ledger::Path ? "set" : "released", StorageAbbr.k === module_value() ? "ok" : "wrong",
            ThreadMarker::Last, exists ThreadReader::Value ? "set" : "released");
    }
}

# Also exercise a reference bound before teardown.
class WarmReader {
    destructor() {
        printf("warm reader: %s\n", exists TopName ? "set" : "released");
    }
}

printf("module before teardown: %y\n", module_value());
WarmReader warm();
delete warm;
save_thread_data("cold", new ThreadReader());
save_thread_data("warm", new WarmReader());
