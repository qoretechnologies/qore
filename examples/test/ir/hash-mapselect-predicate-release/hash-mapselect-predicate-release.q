%modern
# the value of the predicate of a hash map-select is released when the element has been decided on: after the key
# and value expressions and their temporaries, before the element, as the AST interpreter releases it
# (QoreHashMapSelectOperatorNode: the holder of the predicate's value is destroyed before the implicit argument list of
# the element); see hash-mapselect-predicate-release.qtest (qore#8093)

#! the log of the releases of the objects of a case
our list<string> Log;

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

    #! raises an exception for the objects whose names end in 2, returns itself for the others
    Obj check2() {
        if (n =~ /2$/) {
            throw "PRED-ERROR", n;
        }
        return self;
    }
}

#! an iterator that gives two objects: <prefix>1, <prefix>2
class OIt inherits AbstractIterator {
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
        return new Obj(p + i);
    }

    bool valid() {
        return i > 0 && i <= 2;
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

#! a predicate that raises an exception for the second element
Obj sub pred_raise(string v) {
    if (v =~ /2$/) {
        throw "PRED-ERROR", v;
    }
    return new Obj("pred-" + v);
}

#! raises an exception for the second element
int sub raise_on_2(string v) {
    if (v =~ /2$/) {
        throw "MAP-ERROR", v;
    }
    return 1;
}

#! the issue's case: an iterator of objects and a predicate that gives an object
sub issue() {
    hash r = map {$1.str(): 1}, new OIt("e"), new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
}

#! the predicate is false for the second element
sub pred_false() {
    hash r = map {$1.str(): 1}, new OIt("f"), pred_odd($1.str());
    Log += sprintf("value %y", r);
}

#! the key and the value expressions have temporaries of their own
sub map_temps() {
    hash r = map {new Obj("k-" + $1.str()).str(): new Obj("v-" + $1.str()).str()}, new OIt("t"),
        new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
}

#! the value expression gives an object, which the hash keeps
sub map_object_value() {
    hash r = map {$1.str(): new Obj("v-" + $1.str())}, new OIt("v"), new Obj("pred-" + $1.str());
    Log += sprintf("value %y", keys r);
    remove r;
    Log += "removed";
}

#! the key expression gives an object, which is released when it has been inserted, before the predicate's value
sub object_key() {
    hash r = map {new Obj("k-" + $1.str()): 1}, new OIt("ok"), new Obj("pred-" + $1.str());
    Log += sprintf("size %d", r.size());
}

#! the key is the element
sub elem_key() {
    hash r = map {$1: 1}, new OIt("ek"), new Obj("pred-" + $1.str());
    Log += sprintf("size %d", r.size());
}

#! the predicate is the element
sub elem_pred() {
    hash r = map {$1.str(): 1}, new OIt("pe"), $1;
    Log += sprintf("value %y", r);
}

#! the predicate is the element as a Phi
sub phi_pred() {
    hash r = map {$1.str(): 1}, new OIt("pp"), ($2 ?? $1);
    Log += sprintf("value %y", r);
}

#! the predicate is a local object
sub local_pred() {
    Obj o("local-pl");
    hash r = map {$1.str(): 1}, new OIt("pl"), o;
    Log += sprintf("value %y", r);
    Log += "after";
}

#! the predicate is a Phi of a local (NOTHING) and of a Phi of the element
sub local_phi_pred() {
    *Obj o;
    hash r = map {$1.str(): 1}, new OIt("pm"), (o ?? ($2 ?? $1));
    Log += sprintf("value %y", r);
}

#! the predicate is a Phi of a local object and of a Phi of the element
sub local_obj_phi_pred() {
    *Obj o = new Obj("local-pn");
    hash r = map {$1.str(): 1}, new OIt("pn"), (o ?? ($2 ?? $1));
    Log += sprintf("value %y", r);
    Log += "after";
}

#! the predicate is a ternary of the element and a new object
sub ternary_pred() {
    hash r = map {$1.str(): 1}, new OIt("pt"), ($1.str() =~ /1$/ ? $1 : new Obj("pred-" + $1.str()));
    Log += sprintf("value %y", r);
}

#! the source is a list literal of objects
sub list_literal_source() {
    hash r = map {$1.str(): 1}, (new Obj("ll1"), new Obj("ll2")), new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
}

#! the source is a hash literal: its only element
sub hash_literal_source() {
    hash r = map {$1.o.str(): 1}, {"o": new Obj("hl")}, new Obj("pred-" + $1.o.str());
    Log += sprintf("value %y", r);
}

#! the source is the pair iterator of a hash literal
sub hash_literal_iterator_source() {
    hash r = map {$1.key: 1}, {"a": new Obj("hi1"), "b": new Obj("hi2")}.pairIterator(),
        new Obj("pred-" + $1.value.str());
    Log += sprintf("value %y", r);
}

#! the source is a variable: an untyped list of objects
sub variable_source() {
    list l = (new Obj("va1"), new Obj("va2"));
    hash r = map {$1.str(): 1}, l, new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
    Log += "after";
}

#! the source is a typed list of objects
sub typed_list_source() {
    list<Obj> l = (new Obj("tl1"), new Obj("tl2"));
    hash r = map {$1.str(): 1}, l, new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
    Log += "after";
}

#! the source is a typed list of objects, given by a call
list<Obj> sub get_typed_list(string p) {
    return (new Obj(p + "1"), new Obj(p + "2"));
}
sub typed_list_call_source() {
    hash r = map {$1.str(): 1}, get_typed_list("tc"), new Obj("pred-" + $1.str());
    Log += sprintf("value %y", r);
}

#! a hash map-select nested in the value expression of another
sub nested() {
    hash r = map {$1.str(): (map {$1.str(): 1}, new OIt("in-" + $1.str()), new Obj("pin-" + $1.str()))},
        new OIt("o"), new Obj("pout-" + $1.str());
    Log += sprintf("value %y", r);
}

#! the predicate raises for the second element, with and without a handler
sub pred_raises() {
    try {
        hash r = map {$1.str(): 1}, new OIt("pr"), pred_raise($1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub pred_raises_nh_intern() {
    hash r = map {$1.str(): 1}, new OIt("ps"), pred_raise($1.str());
    Log += sprintf("value %y", r);
}
sub pred_raises_nh() {
    no_handler(\pred_raises_nh_intern());
}

#! a method of a Phi of the element raises in the predicate, with and without a handler
sub phi_receiver_pred_raises() {
    try {
        hash r = map {$1.str(): 1}, new OIt("pu"), ($2 ?? $1).check2();
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub phi_receiver_pred_raises_nh_intern() {
    hash r = map {$1.str(): 1}, new OIt("pv"), ($2 ?? $1).check2();
    Log += sprintf("value %y", r);
}
sub phi_receiver_pred_raises_nh() {
    no_handler(\phi_receiver_pred_raises_nh_intern());
}

#! the value expression raises for the second element with the predicate's object live
sub value_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("vr"), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the key expression raises for the second element with the predicate's object live
sub key_raises() {
    try {
        hash r = map {(raise_on_2($1.str()) + 1).toString(): 1}, new OIt("kr"), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises with the key's and the predicate's objects live
sub object_key_value_raises() {
    try {
        hash r = map {new Obj("k-" + $1.str()): raise_on_2($1.str())}, new OIt("kv"), new Obj("pred-" + $1.str());
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises with the predicate's object live; the key is the element
sub elem_key_value_raises() {
    try {
        hash r = map {$1: raise_on_2($1.str())}, new OIt("ev"), new Obj("pred-" + $1.str());
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises with the predicate's object live and temporaries of the key and the value
sub value_raises_temps() {
    try {
        hash r = map {new Obj("k-" + $1.str()).str(): raise_on_2(new Obj("v-" + $1.str()).str())}, new OIt("vt"),
            new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises over a typed list of objects with the predicate's object live
sub typed_list_value_raises() {
    try {
        list<Obj> l = (new Obj("tv1"), new Obj("tv2"));
        hash r = map {$1.str(): raise_on_2($1.str())}, l, new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises over a list literal of objects with the predicate's object live
sub list_literal_value_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, (new Obj("lv1"), new Obj("lv2")), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises; the predicate is the element as a Phi, with and without a handler
sub phi_value_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("pw"), ($2 ?? $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub phi_value_raises_nh_intern() {
    hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("px"), ($2 ?? $1);
    Log += sprintf("value %y", r);
}
sub phi_value_raises_nh() {
    no_handler(\phi_value_raises_nh_intern());
}

#! the value expression raises; the predicate is the element, with and without a handler
sub elem_value_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("py"), $1;
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub elem_value_raises_nh_intern() {
    hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("pz"), $1;
    Log += sprintf("value %y", r);
}
sub elem_value_raises_nh() {
    no_handler(\elem_value_raises_nh_intern());
}

#! the value expression raises; the predicate is a Phi of a local object and of a Phi of the element
sub local_obj_phi_value_raises() {
    *Obj o = new Obj("local-qa");
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("qa"), (o ?? ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}

#! the value expression raises; the predicate is a Phi of a NOTHING local and of a Phi of the element
sub local_phi_value_raises() {
    *Obj o;
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("qb"), (o ?? ($2 ?? $1));
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression raises; the predicate is a ternary of the element and a new object
sub ternary_value_raises() {
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("qc"),
            ($1.str() =~ /2$/ ? new Obj("pred-" + $1.str()) : $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the value expression of an inner hash map-select raises
sub nested_value_raises() {
    try {
        hash r = map {$1.str(): (map {$1.str(): raise_on_2($1.str())}, new OIt("in-" + $1.str()),
            new Obj("pin-" + $1.str()))}, new OIt("qd"), new Obj("pout-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a ternary of the element and a new object over a typed list of objects
sub typed_list_ternary_pred() {
    list<Obj> l = (new Obj("tt1"), new Obj("tt2"));
    hash r = map {$1.str(): 1}, l, ($1.str() =~ /1$/ ? $1 : new Obj("pred-" + $1.str()));
    Log += sprintf("value %y", r);
    Log += "after";
}

#! a predicate that gives an object, in a try block that raises no exception: the calls of the predicate continue in
#! blocks of their own
sub handler_pred() {
    try {
        hash r = map {$1.str(): 1}, new OIt("hp"), new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the same over a typed list of objects
sub typed_list_handler_pred() {
    try {
        list<Obj> l = (new Obj("th1"), new Obj("th2"));
        hash r = map {$1.str(): 1}, l, new Obj("pred-" + $1.str());
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the key is the element as a Phi
sub phi_key() {
    hash r = map {($2 ?? $1): 1}, new OIt("pk"), new Obj("pred-" + $1.str());
    Log += sprintf("size %d", r.size());
}

#! the value expression raises over a typed list of ints with the predicate's object live
sub int_list_value_raises() {
    try {
        list<int> l = (1, 2);
        hash r = map {$1.toString(): raise_on_2("il" + $1)}, l, new Obj("pred-il" + $1);
        Log += sprintf("value %y", r);
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the key is the element as a Phi and the value expression raises, with and without a handler
sub phi_key_value_raises() {
    try {
        hash r = map {($2 ?? $1): raise_on_2($1.str())}, new OIt("ka"), new Obj("pred-" + $1.str());
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub phi_key_value_raises_nh_intern() {
    hash r = map {($2 ?? $1): raise_on_2($1.str())}, new OIt("kb"), ($2 ?? $1);
    Log += sprintf("size %d", r.size());
}
sub phi_key_value_raises_nh() {
    no_handler(\phi_key_value_raises_nh_intern());
}

#! the key and the predicate are the element as Phis
sub phi_key_phi_pred() {
    hash r = map {($2 ?? $1): 1}, new OIt("kc"), ($2 ?? $1);
    Log += sprintf("size %d", r.size());
}

#! takes an object and a value, which are released when it returns
sub take2(Obj a, auto b) {
}

#! the value expression raises over a typed list of ints with the predicate's object live, in an argument of a call
#! whose earlier argument is an object: the predicate's value is released before it
sub int_list_value_raises_arg() {
    try {
        list<int> l = (1, 2);
        take2(new Obj("arg-ia"), map {$1.toString(): raise_on_2("ia" + $1)}, l, new Obj("pred-ia" + $1));
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the key is a Phi of a NOTHING local and of a Phi of the element
sub local_phi_key() {
    *Obj o;
    hash r = map {(o ?? ($2 ?? $1)): 1}, new OIt("kd"), new Obj("pred-" + $1.str());
    Log += sprintf("size %d", r.size());
}

#! the key is the element as a Phi over a typed list of objects and the value expression raises
sub typed_list_phi_key_value_raises() {
    try {
        list<Obj> l = (new Obj("ke1"), new Obj("ke2"));
        hash r = map {($2 ?? $1): raise_on_2($1.str())}, l, new Obj("pred-" + $1.str());
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the key is an object, the predicate the element as a Phi, and the value expression raises
sub object_key_phi_pred_value_raises() {
    try {
        hash r = map {new Obj("k-" + $1.str()): raise_on_2($1.str())}, new OIt("kf"), ($2 ?? $1);
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

#! the predicate is a plain read of a local object, which the operator does not release (qore#8093): over an
#! iterator, over a typed list, a local bool, and the value expression raising with and without a handler
sub plain_local_pred() {
    Obj o("local-laa");
    hash r = map {$1.str(): 1}, new OIt("laa"), o;
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub typed_list_plain_local_pred() {
    Obj o("local-lab");
    list<Obj> l = (new Obj("lab1"), new Obj("lab2"));
    hash r = map {$1.str(): 1}, l, o;
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub bool_local_pred() {
    bool b = True;
    hash r = map {$1.str(): 1}, new OIt("lac"), b;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_raises() {
    Obj o("local-lad");
    try {
        hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("lad"), o;
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}
sub plain_local_pred_raises_nh_intern() {
    Obj o("local-lae");
    hash r = map {$1.str(): raise_on_2($1.str())}, new OIt("lae"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_raises_nh() {
    no_handler(\plain_local_pred_raises_nh_intern());
}

#! the predicate is a plain read of a local that the operator's expression and the statement after it write: the
#! value of the local is released by the write, as the AST interpreter's predicate borrows it (the operator
#! releases its read right after its conversion to a bool, qore#8093)
sub plain_local_pred_written() {
    *Obj o = new Obj("local-laf");
    hash r = map {$1.str(): ((o = NOTHING) ?? mark("w-" + $1.str()))}, new OIt("laf"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_written_after() {
    *Obj o = new Obj("local-lag");
    int n = (map {$1.str(): 1}, new OIt("lag"), o).size() + ((o = NOTHING) ?? 1) + mark("after-write");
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
    *Obj o = new Obj("local-lah");
    hash r = map {$1.str(): clear_ref(\o)}, new OIt("lah"), o;
    Log += "end";
}
sub typed_list_ref_local_pred_written() {
    *Obj o = new Obj("local-lai");
    list<int> l = (1, 2);
    hash r = map {$1.toString(): clear_ref(\o)}, l, o;
    Log += "end";
}
sub ref_local_pred_written_after() {
    *Obj o = new Obj("local-laj");
    int n = (map {$1.str(): 1}, new OIt("laj"), o).size() + clear_ref(\o);
    Log += sprintf("n %d", n);
}

#! the predicate is a plain read of a local that the operator's expression and the statement after it write, in a
#! function that creates a reference to another variable: the release of the read is kept (qore#8093)
sub plain_local_pred_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-lak");
    hash r = map {$1.str(): ((o = NOTHING) ?? mark("w-" + $1.str()))}, new OIt("lak"), o;
    Log += sprintf("size %d", r.size());
}
sub plain_local_pred_written_after_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-lam");
    int n = (map {$1.str(): 1}, new OIt("lam"), o).size() + ((o = NOTHING) ?? 1) + mark("after-write");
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
    "map_temps": \map_temps(),
    "map_object_value": \map_object_value(),
    "object_key": \object_key(),
    "elem_key": \elem_key(),
    "elem_pred": \elem_pred(),
    "phi_pred": \phi_pred(),
    "local_pred": \local_pred(),
    "local_phi_pred": \local_phi_pred(),
    "local_obj_phi_pred": \local_obj_phi_pred(),
    "ternary_pred": \ternary_pred(),
    "typed_list_ternary_pred": \typed_list_ternary_pred(),
    "handler_pred": \handler_pred(),
    "typed_list_handler_pred": \typed_list_handler_pred(),
    "phi_key": \phi_key(),
    "phi_key_value_raises": \phi_key_value_raises(),
    "phi_key_value_raises_nh": \phi_key_value_raises_nh(),
    "phi_key_phi_pred": \phi_key_phi_pred(),
    "int_list_value_raises_arg": \int_list_value_raises_arg(),
    "local_phi_key": \local_phi_key(),
    "typed_list_phi_key_value_raises": \typed_list_phi_key_value_raises(),
    "object_key_phi_pred_value_raises": \object_key_phi_pred_value_raises(),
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
    "int_list_value_raises": \int_list_value_raises(),
    "list_literal_source": \list_literal_source(),
    "hash_literal_source": \hash_literal_source(),
    "hash_literal_iterator_source": \hash_literal_iterator_source(),
    "variable_source": \variable_source(),
    "typed_list_source": \typed_list_source(),
    "typed_list_call_source": \typed_list_call_source(),
    "nested": \nested(),
    "pred_raises": \pred_raises(),
    "pred_raises_nh": \pred_raises_nh(),
    "phi_receiver_pred_raises": \phi_receiver_pred_raises(),
    "phi_receiver_pred_raises_nh": \phi_receiver_pred_raises_nh(),
    "value_raises": \value_raises(),
    "key_raises": \key_raises(),
    "object_key_value_raises": \object_key_value_raises(),
    "elem_key_value_raises": \elem_key_value_raises(),
    "value_raises_temps": \value_raises_temps(),
    "typed_list_value_raises": \typed_list_value_raises(),
    "list_literal_value_raises": \list_literal_value_raises(),
    "phi_value_raises": \phi_value_raises(),
    "phi_value_raises_nh": \phi_value_raises_nh(),
    "elem_value_raises": \elem_value_raises(),
    "elem_value_raises_nh": \elem_value_raises_nh(),
    "local_obj_phi_value_raises": \local_obj_phi_value_raises(),
    "local_phi_value_raises": \local_phi_value_raises(),
    "ternary_value_raises": \ternary_value_raises(),
    "nested_value_raises": \nested_value_raises(),
);

# more than once, so that tiered execution compiles the functions
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
