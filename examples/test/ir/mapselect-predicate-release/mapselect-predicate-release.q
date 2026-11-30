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
);

# more than once, so that tiered execution compiles the functions
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
