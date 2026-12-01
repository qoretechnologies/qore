%modern
# the value of the predicate of a map-select is released when the element has been decided on: after the map
# expression and its temporaries, before the element (or the value of the stage before it), as the AST interpreter's
# functional iterators release it; also when the map-select is a stage of a fused pipeline (a map stage before it, a
# stage after it, a fold, a foreach statement over it); see mapselect-predicate-release.qtest (qore#8049)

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

#! an object whose release is logged; it is a true value as the predicate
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

    string str() {
        return n;
    }

    #! returns itself
    Obj me() {
        return self;
    }

    #! raises an exception for the objects whose names end in 2, returns itself for the others
    Obj check2() {
        if (n =~ /2$/) {
            throw "PRED-ERROR", n;
        }
        return self;
    }
}

#! an iterator that gives two objects: <prefix>1, <prefix>2
class OIt inherits It {
    constructor(string pp) : It(pp) {
    }

    auto getValue() {
        return new Obj(p + i);
    }
}

#! runs \a c, which raises an exception with no handler in its function, and logs the exception
sub no_handler(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a predicate value that is an object for the elements that end in 1 and NOTHING (false) for the others
*Obj sub pred_odd(string v) {
    return v =~ /1$/ ? new Obj("pred-" + v) : NOTHING;
}

#! raises an exception for the second element
int sub raise_on_2(string v) {
    if (v =~ /2$/) {
        throw "MAP-ERROR", v;
    }
    return 1;
}

#! a predicate that raises an exception for the second element
Obj sub pred_raise(string v) {
    if (v =~ /2$/) {
        throw "PRED-ERROR", v;
    }
    return new Obj("pred-" + v);
}

#! the issue's case: the map expression runs a select over a temporary iterator
sub issue() {
    list r = map (select new It("src-" + $1), True).size(), (map $1, new It("e")), new It("pred-" + $1);
    Log += sprintf("value %y", r);
}

#! the predicate is false for the second element: its NOTHING is released at once, with no map expression
sub pred_false() {
    list r = map (select new It("src-" + $1), True).size(), (map $1, new It("e")), pred_odd($1);
    Log += sprintf("value %y", r);
}

#! the map expression has no temporaries; the map stage's value is an object, released after the predicate's value
sub no_temps() {
    list r = map $1.str() + "!", (map new Obj("m-" + $1), new It("e")), new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
}

#! the value of the map-select is not used: each element is a statement of its own
sub void_value() {
    map (select new It("src-" + $1), True).size(), (map $1, new It("e")), new It("pred-" + $1);
    Log += "after";
}

#! a map-select over a map-select over a map
sub nested() {
    list r = map (select new It("o-" + $1), True).size(),
        (map $1 + "x", (map $1, new It("e")), new Obj("pin-" + $1)),
        new Obj("pout-" + $1);
    Log += sprintf("value %y", r);
}

#! a map stage after the map-select
sub stage_after() {
    list r = map $1 + 1, (map (select new It("src-" + $1), True).size(), (map $1, new It("e")),
        new It("pred-" + $1));
    Log += sprintf("value %y", r);
}

#! a select stage before the map-select
sub select_first() {
    list r = map (select new It("src-" + $1), True).size(), (select new It("e"), True), new It("pred-" + $1);
    Log += sprintf("value %y", r);
}

#! a fold over the map-select
sub fold() {
    int r = foldl $1 + $2, (map (select new It("src-" + $1), True).size(), (map $1, new It("e")),
        new It("pred-" + $1));
    Log += sprintf("value %y", r);
}

#! a foreach statement over a map-select over a map
sub foreach_map() {
    foreach int x in (map (select new It("src-" + $1), True).size(), (map $1, new It("e")), new It("pred-" + $1)) {
        Log += sprintf("body %d", x);
    }
    Log += "after";
}

#! a foreach statement over a map-select over an iterator
sub foreach_iterator() {
    foreach int x in (map (select new It("src-" + $1), True).size(), new It("e"), new It("pred-" + $1)) {
        Log += sprintf("body %d", x);
    }
    Log += "after";
}

#! a control: a map-select over an iterator
sub iterator_source() {
    list r = map (select new It("src-" + $1), True).size(), new It("e"), new It("pred-" + $1);
    Log += sprintf("value %y", r);
}

#! a control: a map-select over a typed list
sub typed_list_source() {
    list<string> l = ("e1", "e2");
    list r = map (select new It("src-" + $1), True).size(), l, new It("pred-" + $1);
    Log += sprintf("value %y", r);
}

#! the predicate raises an exception for the second element
sub pred_raises() {
    try {
        list r = map (select new It("src-" + $1), True).size(), (map $1, new It("e")), pred_raise($1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression raises an exception for the second element
sub map_raises() {
    try {
        list r = map raise_on_2($1), (map $1, new It("e")), new Obj("pred-" + $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression of a map-select over an iterator raises an exception for the second element
sub iterator_map_raises() {
    try {
        list r = map raise_on_2($1), new It("e"), new Obj("pred-" + $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression raises an exception with the predicate's value, the map stage's value (the map-select's input)
#! and the element live
sub map_raises_objects() {
    try {
        list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("e")), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a conditional expression (a Phi) and the map expression raises an exception
sub map_raises_phi_pred() {
    try {
        list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("e")),
            ($1.str() =~ /3$/ ? NOTHING : new Obj("pred-" + $1.str()));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a stage after the map-select raises an exception, once the predicate's value has been released
sub later_stage_raises() {
    try {
        list r = map raise_on_2($1.str()), (map new Obj("ms-" + $1), (map $1, new It("e")),
            new Obj("pred-" + $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression of a fold's map-select stage raises an exception
sub fold_raises() {
    try {
        int r = foldl $1 + $2, (map raise_on_2($1), (map $1, new It("e")), new Obj("pred-" + $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression of a map-select over a typed list raises an exception
sub typed_list_map_raises() {
    list<string> l = ("e1", "e2");
    try {
        list r = map raise_on_2($1), l, new Obj("pred-" + $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression of a map-select over a typed list of objects raises an exception
sub typed_object_list_map_raises() {
    try {
        list<Obj> l = (new Obj("l1"), new Obj("l2"));
        list r = map raise_on_2($1.str()), remove l, new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the body of a foreach statement over a map-select raises an exception
sub foreach_body_raises() {
    try {
        foreach Obj o in (map new Obj("m-" + $1), (map $1, new It("e")), new Obj("pred-" + $1)) {
            Log += "body " + o.str();
            raise_on_2(o.str());
        }
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a foreach statement over a map-select is left with break
sub foreach_break() {
    foreach Obj o in (map new Obj("m-" + $1), (map $1, new It("e")), new Obj("pred-" + $1)) {
        Log += "body " + o.str();
        break;
    }
    Log += "after";
}

#! the map expression raises an exception for the second element in a foreach statement
sub foreach_map_raises() {
    try {
        foreach int x in (map raise_on_2($1), (map $1, new It("e")), new Obj("pred-" + $1)) {
            Log += sprintf("body %d", x);
        }
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

# the predicate's value combined with the Phis of the predicate that give the element (qore#8006): the predicate's
# value is the element as a Phi (($2 ?? $1)), a Phi whose incoming value is such a Phi, a value that a method of such a
# Phi gives, or a Phi of the element and an object of its own; an exception in the map expression or the predicate,
# with and without a handler in the function, over an iterator, a typed list, a fused map stage, in a hash map-select
# and in a fold: each value is released once, the predicate's value before the element

#! the predicate is the element as a Phi, the map expression raises for the second element, over an iterator
sub phi_elem_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pa"), ($2 ?? $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is the element itself
sub elem_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pv"), $1;
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! as phi_elem_map_raises() with no handler in the function
sub phi_elem_map_raises_nh_intern() {
    list r = map raise_on_2($1.str()), new OIt("pb"), ($2 ?? $1);
    Log += sprintf("value %y", r);
}
sub phi_elem_map_raises_nh() {
    no_handler(\phi_elem_map_raises_nh_intern());
}

#! the predicate is a Phi of a new object and the element as a Phi; the map expression raises for the second element,
#! for which the predicate gives the element
sub nested_phi_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pc"), ($1.str() =~ /1$/ ? new Obj("pred-" + $1.str()) : ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! as above, with the predicate's new object for the second element
sub nested_phi_obj_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pd"), ($1.str() =~ /2$/ ? new Obj("pred-" + $1.str()) : ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a Phi of the element and a new object
sub ternary_elem_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pf"), ($1.str() =~ /1$/ ? $1 : new Obj("pred-" + $1.str()));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate's value is given by a method of the element as a Phi (the Phi is the receiver), and the map expression
#! raises
sub phi_receiver_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pg"), ($2 ?? $1).me();
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate's method of the element as a Phi raises for the second element
sub phi_receiver_pred_raises() {
    try {
        list r = map $1.str(), new OIt("ph"), ($2 ?? $1).check2();
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! as above with no handler in the function
sub phi_receiver_pred_raises_nh_intern() {
    list r = map $1.str(), new OIt("pi"), ($2 ?? $1).check2();
    Log += sprintf("value %y", r);
}
sub phi_receiver_pred_raises_nh() {
    no_handler(\phi_receiver_pred_raises_nh_intern());
}

#! the predicate is a Phi of a local and the element as a Phi (the predicate's value is that Phi itself, whose incoming
#! value is a Phi that gives the element), over an iterator and a typed list, and a Phi that gives only the element
#! with no implicit argument
sub local_phi_map_raises() {
    *Obj o;
    try {
        list r = map raise_on_2($1.str()), new OIt("pw"), (o ?? ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub local_phi_obj_map_raises() {
    *Obj o = new Obj("local-px");
    try {
        list r = map raise_on_2($1.str()), new OIt("px"), (o ?? ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}
sub typed_list_local_phi_map_raises() {
    *Obj o;
    try {
        list<Obj> l = (new Obj("py1"), new Obj("py2"));
        list r = map raise_on_2($1.str()), remove l, (o ?? ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub elem_ternary_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("pz"), ($1.n == "x" ? $1 : $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a map-select over an iterator of objects whose predicate gives a new object (no Phi) and whose map expression raises
sub obj_iterator_map_raises() {
    try {
        list r = map raise_on_2($1.str()), new OIt("qa"), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a map-select stage of a fused pipeline whose predicate is a local
sub fused_local_map_raises() {
    Obj o("local-qb");
    try {
        list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("qb")), o;
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}

#! a map-select over a typed list of objects whose predicate is the element as a Phi, or a Phi of a new object and it
sub typed_list_phi_map_raises() {
    try {
        list<Obj> l = (new Obj("pj1"), new Obj("pj2"));
        list r = map raise_on_2($1.str()), remove l, ($2 ?? $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub typed_list_nested_phi_map_raises() {
    try {
        list<Obj> l = (new Obj("pk1"), new Obj("pk2"));
        list r = map raise_on_2($1.str()), remove l,
            ($1.str() =~ /2$/ ? new Obj("pred-" + $1.str()) : ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! a map-select after a map stage (a fused pipeline) whose predicate is the stage's value as a Phi, or a Phi of a new
#! object and it, with and without a handler
sub fused_phi_map_raises() {
    try {
        list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("pl")), ($2 ?? $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub fused_nested_phi_map_raises() {
    try {
        list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("pm")),
            ($1.str() =~ /2$/ ? new Obj("pred-" + $1.str()) : ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub fused_phi_map_raises_nh_intern() {
    list r = map raise_on_2($1.str()), (map new Obj("m-" + $1), new It("pn")), ($2 ?? $1);
    Log += sprintf("value %y", r);
}
sub fused_phi_map_raises_nh() {
    no_handler(\fused_phi_map_raises_nh_intern());
}

#! a hash map-select whose predicate is the element as a Phi and whose value expression raises, with and without a
#! handler
sub hash_phi_map_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("po"), ($2 ?? $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub hash_phi_map_raises_nh_intern() {
    hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("pq"), ($2 ?? $1);
    Log += sprintf("value %y", r);
}
sub hash_phi_map_raises_nh() {
    no_handler(\hash_phi_map_raises_nh_intern());
}

#! a fold over a map-select whose predicate is the element as a Phi (or a Phi of a new object and it): normally, the
#! map expression raising with and without a handler, and the fold's expression raising
sub fold_phi() {
    string r = foldl $1 + $2, (map $1.str(), new OIt("pr"), ($2 ?? $1));
    Log += sprintf("value %y", r);
}
sub fold_phi_map_raises() {
    try {
        int r = foldl $1 + $2, (map raise_on_2($1.str()), new OIt("ps"), ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub fold_nested_phi_map_raises() {
    try {
        int r = foldl $1 + $2, (map raise_on_2($1.str()), new OIt("pp"),
            ($1.str() =~ /2$/ ? new Obj("pred-" + $1.str()) : ($2 ?? $1)));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub fold_phi_map_raises_nh_intern() {
    int r = foldl $1 + $2, (map raise_on_2($1.str()), new OIt("pt"), ($2 ?? $1));
    Log += sprintf("value %y", r);
}
sub fold_phi_map_raises_nh() {
    no_handler(\fold_phi_map_raises_nh_intern());
}
sub fold_expr_raises() {
    try {
        Obj r = foldl ($2.check2()), (map $1, new OIt("pu"), ($2 ?? $1));
        Log += sprintf("value %y", r.str());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a ternary of the element and a new object, on the normal path: its value is released in the
#! continue block, which native code lays out after the ternary's blocks (qore#8093)
sub ternary_pred() {
    list r = map $1.str(), new OIt("ra"), ($1.str() =~ /1$/ ? $1 : new Obj("pred-" + $1.str()));
    Log += sprintf("value %y", r);
}

#! the same over a typed list of objects
sub typed_list_ternary_pred() {
    list<Obj> l = (new Obj("rb1"), new Obj("rb2"));
    list r = map $1.str(), l, ($1.str() =~ /1$/ ? $1 : new Obj("pred-" + $1.str()));
    Log += sprintf("value %y", r);
    Log += "after";
}

#! a predicate that gives an object, in a try block that raises no exception: the calls of the predicate continue in
#! blocks of their own (qore#8093)
sub handler_pred() {
    try {
        list r = map $1.str(), new OIt("rc"), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the map expression raises over a typed list of ints with the predicate's object live (qore#8093)
sub int_list_map_raises() {
    try {
        list<int> l = (1, 2);
        list r = map raise_on_2("rd" + $1), l, new Obj("pred-rd" + $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! takes an object and a value, which are released when it returns
sub take2(Obj a, auto b) {
}

#! the same in an argument of a call whose earlier argument is an object: the predicate's value is released before it
#! (qore#8093)
sub int_list_map_raises_arg() {
    try {
        list<int> l = (1, 2);
        take2(new Obj("arg-re"), map raise_on_2("re" + $1), l, new Obj("pred-re" + $1));
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a plain read of a local object, which the operator does not release (qore#8093): over an
#! iterator, over a typed list, a local bool, and the value expression raising with and without a handler
sub plain_local_pred() {
    Obj o("local-lba");
    list r = map $1.str(), new OIt("lba"), o;
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub typed_list_plain_local_pred() {
    Obj o("local-lbb");
    list<Obj> l = (new Obj("lbb1"), new Obj("lbb2"));
    list r = map $1.str(), l, o;
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub bool_local_pred() {
    bool b = True;
    list r = map $1.str(), new OIt("lbc"), b;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_raises() {
    Obj o("local-lbd");
    try {
        list r = map raise_on_2($1.str()), new OIt("lbd"), o;
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}
sub plain_local_pred_raises_nh_intern() {
    Obj o("local-lbe");
    list r = map raise_on_2($1.str()), new OIt("lbe"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_raises_nh() {
    no_handler(\plain_local_pred_raises_nh_intern());
}

#! the predicate is a plain read of a local that the operator's expression and the statement after it write: the
#! value of the local is released by the write, as the AST interpreter's predicate borrows it (the operator
#! releases its read right after its conversion to a bool, qore#8093)
sub plain_local_pred_written() {
    *Obj o = new Obj("local-lbf");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("lbf"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_written_after() {
    *Obj o = new Obj("local-lbg");
    int n = (map $1.str(), new OIt("lbg"), o).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}

#! clears the local that \a r refers to
int sub clear_ref(reference<*Obj> r) {
    r = NOTHING;
    Log += "cleared";
    return 1;
}

#! the predicate is a local that the operator's expression and the statement after it write through a reference
#! (the function creates a reference, so its reads of the local are not plain reads), over an iterator and a typed list
sub ref_local_pred_written() {
    *Obj o = new Obj("local-lbh");
    list r = map clear_ref(\o), new OIt("lbh"), o;
    Log += "end";
}
sub typed_list_ref_local_pred_written() {
    *Obj o = new Obj("local-lbi");
    list<int> l = (1, 2);
    list r = map clear_ref(\o), l, o;
    Log += "end";
}
sub ref_local_pred_written_after() {
    *Obj o = new Obj("local-lbj");
    int n = (map $1.str(), new OIt("lbj"), o).size() + clear_ref(\o);
    Log += sprintf("n %d", n);
}

#! the predicate is a plain read of a local that the operator's expression and the statement after it write, in a
#! function that creates a reference to another variable: the release of the read is kept (qore#8093)
sub plain_local_pred_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-lbk");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("lbk"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_written_after_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-lbm");
    int n = (map $1.str(), new OIt("lbm"), o).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}

#! logs a mark and returns 1
int sub mark(string m) {
    Log += "mark " + m;
    return 1;
}

#! logs a mark and returns it
string sub smark(string m) {
    Log += "mark " + m;
    return m;
}

const Cases = (
    "issue": \issue(),
    "pred_false": \pred_false(),
    "no_temps": \no_temps(),
    "void_value": \void_value(),
    "nested": \nested(),
    "stage_after": \stage_after(),
    "select_first": \select_first(),
    "fold": \fold(),
    "foreach_map": \foreach_map(),
    "foreach_iterator": \foreach_iterator(),
    "iterator_source": \iterator_source(),
    "typed_list_source": \typed_list_source(),
    "pred_raises": \pred_raises(),
    "map_raises": \map_raises(),
    "iterator_map_raises": \iterator_map_raises(),
    "map_raises_objects": \map_raises_objects(),
    "map_raises_phi_pred": \map_raises_phi_pred(),
    "later_stage_raises": \later_stage_raises(),
    "fold_raises": \fold_raises(),
    "typed_list_map_raises": \typed_list_map_raises(),
    "typed_object_list_map_raises": \typed_object_list_map_raises(),
    "foreach_body_raises": \foreach_body_raises(),
    "foreach_break": \foreach_break(),
    "foreach_map_raises": \foreach_map_raises(),
    "phi_elem_map_raises": \phi_elem_map_raises(),
    "elem_map_raises": \elem_map_raises(),
    "phi_elem_map_raises_nh": \phi_elem_map_raises_nh(),
    "nested_phi_map_raises": \nested_phi_map_raises(),
    "nested_phi_obj_map_raises": \nested_phi_obj_map_raises(),
    "ternary_elem_map_raises": \ternary_elem_map_raises(),
    "phi_receiver_map_raises": \phi_receiver_map_raises(),
    "phi_receiver_pred_raises": \phi_receiver_pred_raises(),
    "phi_receiver_pred_raises_nh": \phi_receiver_pred_raises_nh(),
    "local_phi_map_raises": \local_phi_map_raises(),
    "local_phi_obj_map_raises": \local_phi_obj_map_raises(),
    "typed_list_local_phi_map_raises": \typed_list_local_phi_map_raises(),
    "elem_ternary_map_raises": \elem_ternary_map_raises(),
    "obj_iterator_map_raises": \obj_iterator_map_raises(),
    "fused_local_map_raises": \fused_local_map_raises(),
    "typed_list_phi_map_raises": \typed_list_phi_map_raises(),
    "typed_list_nested_phi_map_raises": \typed_list_nested_phi_map_raises(),
    "fused_phi_map_raises": \fused_phi_map_raises(),
    "fused_nested_phi_map_raises": \fused_nested_phi_map_raises(),
    "fused_phi_map_raises_nh": \fused_phi_map_raises_nh(),
    "hash_phi_map_raises": \hash_phi_map_raises(),
    "hash_phi_map_raises_nh": \hash_phi_map_raises_nh(),
    "fold_phi": \fold_phi(),
    "fold_phi_map_raises": \fold_phi_map_raises(),
    "fold_nested_phi_map_raises": \fold_nested_phi_map_raises(),
    "fold_phi_map_raises_nh": \fold_phi_map_raises_nh(),
    "fold_expr_raises": \fold_expr_raises(),
    "ternary_pred": \ternary_pred(),
    "typed_list_ternary_pred": \typed_list_ternary_pred(),
    "handler_pred": \handler_pred(),
    "int_list_map_raises": \int_list_map_raises(),
    "int_list_map_raises_arg": \int_list_map_raises_arg(),
    "plain_local_pred": \plain_local_pred(),
    "typed_list_plain_local_pred": \typed_list_plain_local_pred(),
    "bool_local_pred": \bool_local_pred(),
    "plain_local_pred_raises": \plain_local_pred_raises(),
    "plain_local_pred_raises_nh": \plain_local_pred_raises_nh(),
    "plain_local_pred_written": \plain_local_pred_written(),
    "plain_local_pred_written_after": \plain_local_pred_written_after(),
    "ref_local_pred_written": \ref_local_pred_written(),
    "typed_list_ref_local_pred_written": \typed_list_ref_local_pred_written(),
    "ref_local_pred_written_after": \ref_local_pred_written_after(),
    "plain_local_pred_written_ref_func": \plain_local_pred_written_ref_func(),
    "plain_local_pred_written_after_ref_func": \plain_local_pred_written_after_ref_func(),
);

# more than once, so that tiered execution compiles the functions
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
