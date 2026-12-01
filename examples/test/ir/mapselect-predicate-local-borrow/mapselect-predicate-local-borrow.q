%modern
# the predicate of a map-select or a hash map-select that is an object cast of a local (cast<*Obj>(o)) or a Phi of
# such values (o ?? o, c ? o : cast<*Obj>(o)) borrows the value of the local, as a plain read of it does: when the
# operator's expressions or the rest of the statement write the local, its value is released by the write, as by the
# AST interpreter; see mapselect-predicate-local-borrow.qtest (qore#8125)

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

#! clears the local that \a r refers to
int sub clear_ref(reference<*Obj> r) {
    r = NOTHING;
    Log += "cleared";
    return 1;
}

#! runs \a c, which raises an exception with no handler in its function, and logs the exception
sub no_handler(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
}

# --- map-select: the map expression writes the local

sub cast_written() {
    *Obj o = new Obj("local-ca");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ca"), cast<*Obj>(o);
    Log += sprintf("size %d", r.size());
}
sub phi_written() {
    *Obj o = new Obj("local-cb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cb"), (o ?? o);
    Log += sprintf("size %d", r.size());
}
sub ternary_written() {
    bool f = True;
    *Obj o = new Obj("local-cc");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cc"), (f ? o : cast<*Obj>(o));
    Log += sprintf("size %d", r.size());
}
sub value_coalescing_written() {
    *Obj o = new Obj("local-cd");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cd"), (o ?* cast<*Obj>(o));
    Log += sprintf("size %d", r.size());
}
sub cast_phi_written() {
    *Obj o = new Obj("local-ce");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ce"), cast<*Obj>(o ?? o);
    Log += sprintf("size %d", r.size());
}
sub typed_list_cast_written() {
    *Obj o = new Obj("local-cf");
    list<Obj> l = (new Obj("cf1"), new Obj("cf2"));
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), l, cast<*Obj>(o);
    Log += sprintf("size %d", r.size());
}
sub typed_list_phi_written() {
    *Obj o = new Obj("local-cg");
    list<Obj> l = (new Obj("cg1"), new Obj("cg2"));
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), l, (o ?? o);
    Log += sprintf("size %d", r.size());
}

# --- map-select: the rest of the statement writes the local, or nothing does

sub cast_written_after() {
    *Obj o = new Obj("local-ch");
    int n = (map $1.str(), new OIt("ch"), cast<*Obj>(o)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub phi_written_after() {
    *Obj o = new Obj("local-ci");
    int n = (map $1.str(), new OIt("ci"), (o ?? o)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub cast_not_written() {
    Obj o("local-cj");
    list r = map $1.str(), new OIt("cj"), cast<Obj>(o);
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub phi_not_written() {
    *Obj o = new Obj("local-ck");
    list r = map $1.str(), new OIt("ck"), (o ?? o);
    Log += sprintf("size %d", r.size());
    Log += "after";
}

# --- map-select: references and exceptions

#! a function that creates a reference to another variable keeps the releases (see releasePlainLocalReadsBeforeWrites())
sub cast_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-cl");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cl"), cast<*Obj>(o);
    Log += sprintf("size %d", r.size());
}
sub phi_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-cm");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cm"), (o ?? o);
    Log += sprintf("size %d", r.size());
}
#! the local is written through a reference (its reads are then not plain reads)
sub cast_ref_written() {
    *Obj o = new Obj("local-cn");
    list r = map clear_ref(\o), new OIt("cn"), cast<*Obj>(o);
    Log += "end";
}
#! the map expression writes the local and then raises an exception
sub cast_written_raises() {
    *Obj o = new Obj("local-co");
    try {
        list r = map ((o = NOTHING) ?? raise_mark("w-" + $1.str())), new OIt("co"), cast<*Obj>(o);
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}
sub phi_written_raises_nh_intern() {
    *Obj o = new Obj("local-cp");
    list r = map ((o = NOTHING) ?? raise_mark("w-" + $1.str())), new OIt("cp"), (o ?? o);
    Log += sprintf("size %d", r.size());
}
sub phi_written_raises_nh() {
    no_handler(\phi_written_raises_nh_intern());
}

#! the cast in a try block (a call that can raise ends its block)
sub cast_try_written() {
    *Obj o = new Obj("local-cq");
    try {
        list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cq"), cast<*Obj>(o);
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s", ex.err);
    }
}
#! the cast raises an exception for the second element, whose local the first one's map expression cleared
sub cast_try_raises() {
    *Obj o = new Obj("local-cr");
    try {
        list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("cr"), cast<Obj>(o);
        Log += sprintf("size %d", r.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s", ex.err);
    }
}

# --- a map-select stage of a fused pipeline (over a map), of a fold and of a foreach statement

sub fused_cast_written() {
    *Obj o = new Obj("local-fa");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("fa")), cast<*Obj>(o);
    Log += sprintf("size %d", r.size());
}
sub fused_phi_written() {
    *Obj o = new Obj("local-fb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("fb")), (o ?? o);
    Log += sprintf("size %d", r.size());
}
sub fused_plain_written() {
    *Obj o = new Obj("local-fc");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("fc")), o;
    Log += sprintf("size %d", r.size());
}
sub fused_cast_not_written() {
    *Obj o = new Obj("local-fd");
    list r = map $1.str(), (map $1, new OIt("fd")), cast<*Obj>(o);
    Log += sprintf("size %d", r.size());
    Log += "after";
}
sub fold_cast_written() {
    *Obj o = new Obj("local-fe");
    string s = foldl $1 + $2, (map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("fe")),
        cast<*Obj>(o));
    Log += sprintf("value %y", s);
}
sub foreach_phi_written() {
    *Obj o = new Obj("local-ff");
    foreach string s in (map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("ff")), (o ?? o)) {
        Log += "body " + s;
    }
    Log += "after";
}

# --- a Phi of the local and a constant; an assignment, whose value the AST interpreter's predicate holds

sub phi_const_written() {
    *Obj o = new Obj("local-ga");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ga"), ($1.n == "ga2" ? NOTHING : o);
    Log += sprintf("size %d", r.size());
}
sub coalesce_const_written() {
    *Obj o = new Obj("local-gb");
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("gb"), (o ?? NOTHING);
    Log += sprintf("size %d", r.size());
}
sub assign_written() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("gc"), (o = new Obj("a-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub cast_assign_written() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("gd"), cast<*Obj>(o = new Obj("a-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub phi_assign_written() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("ge"), ((o = new Obj("a-" + $1.str())) ?? o);
    Log += sprintf("size %d", r.size());
}
#! the predicate assigns another local, which the map expression clears with the predicate's local
sub assign_local_written() {
    *Obj o;
    *Obj p = new Obj("p-gf");
    list r = map ((o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())), new OIt("gf"), (o = p);
    Log += sprintf("size %d", r.size());
}
sub fused_cast_assign_written() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), (map $1, new OIt("gg")),
        cast<*Obj>(o = new Obj("a-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub hash_assign_written() {
    *Obj o;
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("gh"), (o = new Obj("a-" + $1.str()));
    Log += sprintf("size %d", h.size());
}
sub hash_phi_const_written() {
    *Obj o = new Obj("local-gi");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("gi"), (o ?? NOTHING);
    Log += sprintf("size %d", h.size());
}

# --- hash map-select: the key or the value expression writes the local

sub hash_cast_written_value() {
    *Obj o = new Obj("local-ha");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("ha"), cast<*Obj>(o);
    Log += sprintf("size %d", h.size());
}
sub hash_cast_written_key() {
    *Obj o = new Obj("local-hb");
    hash h = map {((o = NOTHING) ?? smark("w-" + $1.str())): 1}, new OIt("hb"), cast<*Obj>(o);
    Log += sprintf("size %d", h.size());
}
sub hash_phi_written_value() {
    *Obj o = new Obj("local-hc");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("hc"), (o ?? o);
    Log += sprintf("size %d", h.size());
}
sub hash_phi_written_key() {
    *Obj o = new Obj("local-hd");
    hash h = map {((o = NOTHING) ?? smark("w-" + $1.str())): 1}, new OIt("hd"), (o ?? o);
    Log += sprintf("size %d", h.size());
}
sub hash_ternary_written_value() {
    bool f = True;
    *Obj o = new Obj("local-he");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("he"), (f ? o : cast<*Obj>(o));
    Log += sprintf("size %d", h.size());
}
sub hash_typed_list_cast_written() {
    *Obj o = new Obj("local-hf");
    list<Obj> l = (new Obj("hf1"), new Obj("hf2"));
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, l, cast<*Obj>(o);
    Log += sprintf("size %d", h.size());
}
sub hash_typed_list_phi_written() {
    *Obj o = new Obj("local-hg");
    list<Obj> l = (new Obj("hg1"), new Obj("hg2"));
    hash h = map {((o = NOTHING) ?? smark("w-" + $1.str())): 1}, l, (o ?? o);
    Log += sprintf("size %d", h.size());
}

# --- hash map-select: the rest of the statement writes the local, references, exceptions

sub hash_cast_written_after() {
    *Obj o = new Obj("local-hh");
    int n = (map {$1.str(): 1}, new OIt("hh"), cast<*Obj>(o)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}
sub hash_phi_not_written() {
    *Obj o = new Obj("local-hi");
    hash h = map {$1.str(): 1}, new OIt("hi"), (o ?? o);
    Log += sprintf("size %d", h.size());
    Log += "after";
}
sub hash_phi_written_ref_func() {
    int x;
    reference rx = \x;
    *Obj o = new Obj("local-hj");
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("hj"), (o ?? o);
    Log += sprintf("size %d", h.size());
}
sub hash_cast_written_raises() {
    *Obj o = new Obj("local-hk");
    try {
        hash h = map {$1.str(): (o = NOTHING) ?? raise_mark("w-" + $1.str())}, new OIt("hk"), cast<*Obj>(o);
        Log += sprintf("size %d", h.size());
    } catch (hash<ExceptionInfo> ex) {
        Log += sprintf("catch %s %y", ex.err, ex.desc);
    }
    Log += "after";
}

const Cases = (
    "cast_written": \cast_written(),
    "phi_written": \phi_written(),
    "ternary_written": \ternary_written(),
    "value_coalescing_written": \value_coalescing_written(),
    "cast_phi_written": \cast_phi_written(),
    "typed_list_cast_written": \typed_list_cast_written(),
    "typed_list_phi_written": \typed_list_phi_written(),
    "cast_written_after": \cast_written_after(),
    "phi_written_after": \phi_written_after(),
    "cast_not_written": \cast_not_written(),
    "phi_not_written": \phi_not_written(),
    "cast_written_ref_func": \cast_written_ref_func(),
    "phi_written_ref_func": \phi_written_ref_func(),
    "cast_ref_written": \cast_ref_written(),
    "cast_written_raises": \cast_written_raises(),
    "phi_written_raises_nh": \phi_written_raises_nh(),
    "cast_try_written": \cast_try_written(),
    "cast_try_raises": \cast_try_raises(),
    "fused_cast_written": \fused_cast_written(),
    "fused_phi_written": \fused_phi_written(),
    "fused_plain_written": \fused_plain_written(),
    "fused_cast_not_written": \fused_cast_not_written(),
    "fold_cast_written": \fold_cast_written(),
    "foreach_phi_written": \foreach_phi_written(),
    "phi_const_written": \phi_const_written(),
    "coalesce_const_written": \coalesce_const_written(),
    "assign_written": \assign_written(),
    "cast_assign_written": \cast_assign_written(),
    "phi_assign_written": \phi_assign_written(),
    "assign_local_written": \assign_local_written(),
    "fused_cast_assign_written": \fused_cast_assign_written(),
    "hash_assign_written": \hash_assign_written(),
    "hash_phi_const_written": \hash_phi_const_written(),
    "hash_cast_written_value": \hash_cast_written_value(),
    "hash_cast_written_key": \hash_cast_written_key(),
    "hash_phi_written_value": \hash_phi_written_value(),
    "hash_phi_written_key": \hash_phi_written_key(),
    "hash_ternary_written_value": \hash_ternary_written_value(),
    "hash_typed_list_cast_written": \hash_typed_list_cast_written(),
    "hash_typed_list_phi_written": \hash_typed_list_phi_written(),
    "hash_cast_written_after": \hash_cast_written_after(),
    "hash_phi_not_written": \hash_phi_not_written(),
    "hash_phi_written_ref_func": \hash_phi_written_ref_func(),
    "hash_cast_written_raises": \hash_cast_written_raises(),
);

# more than once, so that the JIT runs each function compiled after its first call, and tiered execution compiles it
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
