%modern
# the predicate of a map-select, a hash map-select or a select that borrows the value of a local on some paths only
# (o ?? new Obj(), o ?? $1), whose value is released on each path as the AST interpreter's predicate holds it; a
# select's predicate that borrows the value of a local (cast<*Obj>(o), o ?? o); a Phi of a local and a number or an
# enum constant; see mapselect-predicate-mixed-borrow.qtest (qore#8156)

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

enum E {
    A = 1,
}

#! an object whose release is not logged: the constant below is released when the program ends
class Quiet {
}

#! an object constant, which its entry keeps
const CO = new Quiet();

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

#! logs a mark and raises an exception
string sub raise_mark(string m) {
    Log += "mark " + m;
    throw "MAP-ERROR", m;
}

#! returns a new object
Obj sub mk(string n) {
    return new Obj(n);
}

#! returns \a x if it is an object, otherwise a new object
Obj sub idobj(auto x) {
    return x instanceof Obj ? x : new Obj("none");
}

#! returns a new hash of \a x
hash sub mkh(auto x) {
    return {"a": x};
}

#! runs \a c, which raises an exception with no handler in its function, and logs the exception
sub no_handler(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

# --- a Phi of the local and a value of its own or the element: the map expression writes the local

sub new_written() {
    *Obj o = new Obj("local-ma");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ma"), (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub call_written() {
    *Obj o = new Obj("local-mb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("mb"), (o ?? mk("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub elem_written() {
    *Obj o = new Obj("local-mc");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("mc"), (o ?? $1);
    Log += sprintf("size %d", r.size());
}
sub value_coalescing_written() {
    *Obj o = new Obj("local-md");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("md"), (o ?* new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub two_locals_written() {
    *Obj o = new Obj("local-me");
    *Obj p = new Obj("local-p-me");
    list r = map ((o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())), new OIt("me"),
        (o ?? p ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub typed_list_new_written() {
    *Obj o = new Obj("local-mf");
    list<Obj> l = (new Obj("mf1"), new Obj("mf2"));
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), l, (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub typed_list_elem_written() {
    *Obj o = new Obj("local-mg");
    list<Obj> l = (new Obj("mg1"), new Obj("mg2"));
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), l, (o ?? $1);
    Log += sprintf("size %d", r.size());
}
sub new_written_after() {
    *Obj o = new Obj("local-mh");
    int n = (map $1.str(), new OIt("mh"), (o ?? new Obj("new"))).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub new_not_written() {
    *Obj o = new Obj("local-mi");
    list r = map $1.str(), new OIt("mi"), (o ?? new Obj("new"));
    Log += sprintf("size %d", r.size());
    Log += "after";
}
#! the local is NOTHING: the predicate's value is the new object on every element
sub new_null_local() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("mj"), (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
#! a function that creates a reference keeps the releases of the reads
sub new_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-mk");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("mk"), (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub new_written_raises() {
    *Obj o = new Obj("local-ml");
    try {
        list r = map ((o = NOTHING) ?? raise_mark("w-" + $1.str())), new OIt("ml"), (o ?? new Obj("new"));
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
#! the local is NOTHING and the map expression raises: the new object is released by the operator's exception
#! cleanup (without a handler in the function, the frame's exit releases it after the operator's iterator in the
#! compiled modes, as any predicate's value: qore#8085)
sub new_null_raises() {
    *Obj o;
    try {
        list r = map raise_mark("m-" + $1.str()), new OIt("mm"), (o ?? new Obj("new-mm"));
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}
sub fused_new_written() {
    *Obj o = new Obj("local-mn");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("mn")),
        (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub foreach_elem_written() {
    *Obj o = new Obj("local-mo");
    foreach string s in (map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("mo")), (o ?? $1)) {
        Log += "body " + s;
    }
    Log += "after";
}

# --- shapes that keep the release of the element: the predicate writes the local, or the left operand is not a
# local

sub pred_writes_local() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("na"), (o ?? (o = new Obj("a-" + $1.str())));
    Log += sprintf("size %d", r.size());
}
sub left_call() {
    *Obj o = new Obj("local-nb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("nb"), (mk("call-" + $1.str()) ?? o);
    Log += sprintf("size %d", r.size());
}

#! the left operand can leave a local set when the right one is chosen (the branch of a ternary that is not chosen, a
#! ?? under ?*): the right operand gives the object of that local with a reference of its own, which the predicate
#! holds until the element has been decided on
sub ternary_left_own() {
    *Obj p;
    *Obj q = new Obj("local-nd");
    bool c = True;
    list r = map ((q = NOTHING) ?? smark("w-" + $1.str())), new OIt("nd"), ((c ? p : q) ?? idobj(q));
    Log += sprintf("size %d", r.size());
}
sub null_in_value_coalescing_own() {
    auto p = 0;
    *Obj q = new Obj("local-ne");
    list r = map ((q = NOTHING) ?? smark("w-" + $1.str())), new OIt("ne"), ((p ?? q) ?* idobj(q));
    Log += sprintf("size %d", r.size());
}
sub ternary_left_equal_hash() {
    *hash p;
    *hash q = {"a": new Obj("local-nf")};
    bool c = True;
    list r = map ((q = NOTHING) ?? smark("w-" + $1.str())), new OIt("nf"), ((c ? p : q) ?? mkh(q.a));
    Log += sprintf("size %d", r.size());
}

#! the right operand reads a local that holds an object when it is chosen and gives that object with a reference of its
#! own, which the predicate holds until the element has been decided on
sub right_ternary_own() {
    *Obj o;
    *Obj p = new Obj("local-ng");
    bool c = False;
    list r = map ((p = NOTHING) ?? smark("w-" + $1.str())), new OIt("ng"), (o ?? (c ? p : idobj(p)));
    Log += sprintf("size %d", r.size());
}
sub right_null_in_value_coalescing_own() {
    *Obj o;
    auto p = 0;
    *Obj q = new Obj("local-nh");
    list r = map ((q = NOTHING) ?? smark("w-" + $1.str())), new OIt("nh"), (o ?? ((p ?? q) ?* idobj(q)));
    Log += sprintf("size %d", r.size());
}
sub right_cast_ternary_own() {
    *Obj o;
    *Obj p = new Obj("local-ni");
    bool c = False;
    list r = map ((p = NOTHING) ?? smark("w-" + $1.str())), new OIt("ni"), (o ?? cast<*Obj>(c ? p : idobj(p)));
    Log += sprintf("size %d", r.size());
}

# --- hash map-select

sub hash_new_written_value() {
    *Obj o = new Obj("local-ha");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("ha"),
        (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", h.size());
}
sub hash_elem_written_key() {
    *Obj o = new Obj("local-hb");
    hash h = map {((o = NOTHING) ?? smark("w-" + $1.str())): 1}, new OIt("hb"), (o ?? $1);
    Log += sprintf("size %d", h.size());
}
sub hash_typed_list_new_written() {
    *Obj o = new Obj("local-hc");
    list<Obj> l = (new Obj("hc1"), new Obj("hc2"));
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, l, (o ?? new Obj("new-" + $1.str()));
    Log += sprintf("size %d", h.size());
}

# --- select: the rest of the statement writes the local, or a map stage after a select stage does

sub select_cast_written_after() {
    *Obj o = new Obj("local-sa");
    int n = (select (new Obj("sa1"), new Obj("sa2")), cast<*Obj>(o)).size() + ((o = NOTHING) ?? 1)
        + mark("after-write");
    Log += sprintf("n %d", n);
}
sub select_phi_written_after() {
    *Obj o = new Obj("local-sb");
    int n = (select (new Obj("sb1"), new Obj("sb2")), (o ?? o)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub select_iterator_cast_written_after() {
    *Obj o = new Obj("local-sc");
    int n = (select new OIt("sc"), cast<*Obj>(o)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub select_new_written_after() {
    *Obj o = new Obj("local-sd");
    int n = (select new OIt("sd"), (o ?? new Obj("new"))).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub fused_select_cast_written() {
    *Obj o = new Obj("local-se");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (select new OIt("se"), cast<*Obj>(o));
    Log += sprintf("size %d", r.size());
}
sub fused_select_phi_written() {
    *Obj o = new Obj("local-sf");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (select new OIt("sf"), (o ?? o));
    Log += sprintf("size %d", r.size());
}
sub fused_select_new_written() {
    *Obj o = new Obj("local-sg");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (select new OIt("sg"), (o ?? new Obj("new")));
    Log += sprintf("size %d", r.size());
}
sub select_cast_not_written() {
    Obj o("local-sh");
    list r = select new OIt("sh"), cast<Obj>(o);
    Log += sprintf("size %d", r.size());
    Log += "after";
}

# --- a Phi of the local and a number or an enum constant

sub number_written() {
    *Obj o = new Obj("local-ca");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ca"), (o ?? 1.5n);
    Log += sprintf("size %d", r.size());
}
sub enum_written() {
    *Obj o = new Obj("local-cb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cb"), (o ?? E::A);
    Log += sprintf("size %d", r.size());
}
sub object_constant_written() {
    *Obj o = new Obj("local-cd");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cd"), (o ?? CO);
    Log += sprintf("size %d", r.size());
}
sub value_coalescing_object_constant_written() {
    *Obj o = new Obj("local-ce");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ce"), (o ?* CO);
    Log += sprintf("size %d", r.size());
}
sub select_object_constant_written_after() {
    *Obj o = new Obj("local-cf");
    int n = (select new OIt("cf"), (o ?? CO)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub hash_number_written() {
    *Obj o = new Obj("local-cc");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("cc"), (o ?? 2.5n);
    Log += sprintf("size %d", h.size());
}

const Cases = (
    "new_written": \new_written(),
    "call_written": \call_written(),
    "elem_written": \elem_written(),
    "value_coalescing_written": \value_coalescing_written(),
    "two_locals_written": \two_locals_written(),
    "typed_list_new_written": \typed_list_new_written(),
    "typed_list_elem_written": \typed_list_elem_written(),
    "new_written_after": \new_written_after(),
    "new_not_written": \new_not_written(),
    "new_null_local": \new_null_local(),
    "new_written_ref_func": \new_written_ref_func(),
    "new_written_raises": \new_written_raises(),
    "new_null_raises": \new_null_raises(),
    "fused_new_written": \fused_new_written(),
    "foreach_elem_written": \foreach_elem_written(),
    "pred_writes_local": \pred_writes_local(),
    "left_call": \left_call(),
    "ternary_left_own": \ternary_left_own(),
    "null_in_value_coalescing_own": \null_in_value_coalescing_own(),
    "ternary_left_equal_hash": \ternary_left_equal_hash(),
    "right_ternary_own": \right_ternary_own(),
    "right_null_in_value_coalescing_own": \right_null_in_value_coalescing_own(),
    "right_cast_ternary_own": \right_cast_ternary_own(),
    "hash_new_written_value": \hash_new_written_value(),
    "hash_elem_written_key": \hash_elem_written_key(),
    "hash_typed_list_new_written": \hash_typed_list_new_written(),
    "select_cast_written_after": \select_cast_written_after(),
    "select_phi_written_after": \select_phi_written_after(),
    "select_iterator_cast_written_after": \select_iterator_cast_written_after(),
    "select_new_written_after": \select_new_written_after(),
    "fused_select_cast_written": \fused_select_cast_written(),
    "fused_select_phi_written": \fused_select_phi_written(),
    "fused_select_new_written": \fused_select_new_written(),
    "select_cast_not_written": \select_cast_not_written(),
    "number_written": \number_written(),
    "enum_written": \enum_written(),
    "hash_number_written": \hash_number_written(),
    "object_constant_written": \object_constant_written(),
    "value_coalescing_object_constant_written": \value_coalescing_object_constant_written(),
    "select_object_constant_written_after": \select_object_constant_written_after(),
);

# more than once, so that the JIT runs each function compiled after its first call, and tiered execution compiles it
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
