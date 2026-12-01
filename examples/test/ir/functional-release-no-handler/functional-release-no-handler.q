%modern
# the values that a functional operator holds from the current element (the value of a map-select's predicate, the
# values of the map stages of a fused pipeline) are released before the operator's iterator when an exception leaves
# a function that has no handler around the operator, as the AST interpreter's functional iterators release them;
# also when the operator completes and the function goes on; see functional-release-no-handler.qtest (qore#8085)

#! the log of the releases of the objects of a case
our list<string> Log;

#! an iterator that gives two elements: <prefix>1, <prefix>2
class It inherits AbstractIterator {
    public {
        string p;
        int i = 0;
    }

    constructor(string pp) {
        p = pp;
    }

    destructor() {
        Log += "rel it " + p;
    }

    bool next() {
        ++i;
        return i <= 2;
    }

    auto getValue() {
        return p + i;
    }

    bool valid() {
        return i > 0 && i <= 2;
    }
}

#! an object whose release is logged
class Obj {
    public {
        string n;
    }

    constructor(string nn) {
        n = nn;
    }

    destructor() {
        Log += "rel obj " + n;
    }

    Obj me() {
        return self;
    }
}

#! raises MAP-ERROR for the second element
int sub thr(auto v) {
    if (v =~ /2/) {
        throw "MAP-ERROR", v;
    }
    return 1;
}

int sub one(auto v) {
    return 1;
}

# no handler in the function: the exception leaves it from the loop
# a map stage's value is an object; the next map stage raises
sub stage_raises() {
    list<auto> r = map thr($1.n), (map new Obj("m-" + $1), new It("a"));
}

# map-select over an iterator; the map expression raises with the predicate's value live
sub native_raises() {
    list<auto> r = map thr($1), new It("b"), new Obj("pred-" + $1);
}

# map-select stage of a fused pipeline; the map expression raises with the predicate's value live
sub fused_raises() {
    list<auto> r = map thr($1), (map $1, new It("c")), new Obj("pred-" + $1);
}

# the loops complete; an exception leaves the function after them: nothing that the loop held is released again
sub stage_after() {
    list<auto> r = map one($1.n), (map new Obj("m-" + $1), new It("d"));
    throw "AFTER", r.size();
}

sub native_after() {
    list<auto> r = map one($1), new It("e"), new Obj("pred-" + $1);
    throw "AFTER", r.size();
}

sub fused_after() {
    list<auto> r = map one($1), (map $1, new It("f")), new Obj("pred-" + $1);
    throw "AFTER", r.size();
}

# the loops complete and the function returns
int sub stage_ok() {
    return (map one($1.n), (map new Obj("m-" + $1), new It("g"))).size();
}

int sub native_ok() {
    return (map one($1), new It("h"), new Obj("pred-" + $1)).size();
}

int sub fused_ok() {
    return (map one($1), (map $1, new It("i")), new Obj("pred-" + $1)).size();
}

#! an iterator that gives two objects: <prefix>1, <prefix>2
class ObjIt inherits It {
    constructor(string pp) : It(pp) {
    }

    auto getValue() {
        return new Obj(p + i);
    }
}

#! raises MAP-ERROR for the second object
int sub thr_obj(Obj o) {
    if (o.n =~ /2/) {
        throw "MAP-ERROR", o.n;
    }
    return 1;
}

# the predicate's value is a Phi of the element and a new object
sub native_phi_raises() {
    list<auto> r = map thr_obj($1), new ObjIt("j"), ($1.n =~ /1/ ? $1 : new Obj("pred-" + $1.n));
}

sub fused_phi_raises() {
    list<auto> r = map thr_obj($1), (map $1, new ObjIt("k")), ($1.n =~ /1/ ? $1 : new Obj("pred-" + $1.n));
}

#! returns a new object for \a o
Obj sub mk(Obj o) {
    return new Obj(o.n + "x");
}

#! raises BODY for the object named \a name
Obj sub body(Obj o, string name) {
    if (o.n == name) {
        throw "BODY", o.n;
    }
    return o;
}

# a map-select stage over two map stages, whose predicate reads the stage's input through a Phi ($2 is NOTHING there),
# and an outer map whose expression raises for the first element: the Phi's value, the stage's input, is released
# before the value of the stage and the iterator (qore#8095)
sub nh_msel_later() {
    list<auto> r = map body($1, "l1xx"), (map mk($1), (map mk($1), new ObjIt("l")), ($2 ?? $1).me());
}

#! runs a case and prints its log
sub run(string name, code c) {
    Log = ();
    try {
        auto v = c();
        Log += sprintf("value %y", v);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    printf("%s: %s\n", name, Log.join("; "));
}

# each case three times: the compiled modes compile the functions on later calls
for (int i = 0; i < 3; ++i) {
    run("stage_raises", \stage_raises());
    run("native_raises", \native_raises());
    run("fused_raises", \fused_raises());
    run("stage_after", \stage_after());
    run("native_after", \native_after());
    run("fused_after", \fused_after());
    run("stage_ok", \stage_ok());
    run("native_ok", \native_ok());
    run("fused_ok", \fused_ok());
    run("native_phi_raises", \native_phi_raises());
    run("fused_phi_raises", \fused_phi_raises());
    run("nh_msel_later", \nh_msel_later());
}
