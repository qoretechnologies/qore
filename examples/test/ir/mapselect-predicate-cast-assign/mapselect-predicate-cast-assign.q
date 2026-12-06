%modern
# a cast of an assignment in the predicate or the expression of a functional operator: the AST interpreter holds the
# assignment's value, which the cast takes as a temporary, until the element has been decided on, as for a cast of a
# call or of an assignment of a new object; see mapselect-predicate-cast-assign.qtest (qore#8156)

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

#! logs a mark and returns it
string sub smark(string m) {
    Log += "mark " + m;
    return m;
}

#! logs a mark and returns 1
int sub mark(string m) {
    Log += "mark " + m;
    return 1;
}

#! returns a new object for the element \a e
Obj sub mk(Obj e) {
    return new Obj("mk-" + e.str());
}

# --- map-select: the map expression clears the locals that the predicate's assignment read and wrote

sub cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-a");
    list r = map ((o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())), new OIt("a"), cast<*Obj>(o = p);
    Log += sprintf("size %d", r.size());
}
sub cast_assign_elem() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("b"), cast<*Obj>(o = $1);
    Log += sprintf("size %d", r.size());
}
sub cast_assign_new() {
    *Obj o;
    list r = map ((o = NOTHING) ?? smark("w-" + $1.str())), new OIt("c"), cast<*Obj>(o = new Obj("new-" + $1.str()));
    Log += sprintf("size %d", r.size());
}
sub assign_local() {
    *Obj o;
    *Obj p = new Obj("local-d");
    list r = map ((o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())), new OIt("d"), (o = p);
    Log += sprintf("size %d", r.size());
}
sub cast_call() {
    list r = map smark("m-" + $1.str()), new OIt("e"), cast<*Obj>(mk($1));
    Log += sprintf("size %d", r.size());
}
sub typed_list_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-f");
    list<Obj> l = (new Obj("f1"), new Obj("f2"));
    list r = map ((o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())), l, cast<*Obj>(o = p);
    Log += sprintf("size %d", r.size());
}

# --- hash map-select

sub hash_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-g");
    hash h = map {$1.str(): (o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())}, new OIt("g"),
        cast<*Obj>(o = p);
    Log += sprintf("size %d", h.size());
}
sub hash_cast_assign_elem() {
    *Obj o;
    hash h = map {$1.str(): (o = NOTHING) ?? smark("w-" + $1.str())}, new OIt("h"), cast<*Obj>(o = $1);
    Log += sprintf("size %d", h.size());
}
sub hash_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-i");
    hash h = map {$1.str(): (o = NOTHING) ?? (p = NOTHING) ?? smark("w-" + $1.str())}, new OIt("i"), (o = p);
    Log += sprintf("size %d", h.size());
}

# --- select: the statement clears the locals after the operator

sub select_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-j");
    int n = (select new OIt("j"), cast<*Obj>(o = p)).size() + ((o = NOTHING) ?? (p = NOTHING) ?? 1)
        + mark("after-write");
    Log += sprintf("n %d", n);
}
sub select_cast_assign_elem() {
    *Obj o;
    int n = (select new OIt("k"), cast<*Obj>(o = $1)).size() + ((o = NOTHING) ?? 1) + mark("after-write");
    Log += sprintf("n %d", n);
}

# --- the other operators whose expressions run for each element: map, hash map, foldl, a streaming operator (with no
# call in the expression, which would give it a scope for each element anyway)

sub map_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-l");
    list r = map (cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $1.n)), new OIt("l");
    Log += sprintf("value %y", r);
}
sub hash_map_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-m");
    hash h = map {$1.n: cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $1.n)}, new OIt("m");
    Log += sprintf("value %y", h);
}
sub mapselect_expr_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-p");
    list r = map (cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $1.n)), new OIt("p"), $1;
    Log += sprintf("value %y", r);
}
sub hash_map_key_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-q");
    hash h = map {cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $1.n): 1}, new OIt("q");
    Log += sprintf("value %y", h);
}
sub hash_mapselect_value_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-r");
    hash h = map {$1.n: cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $1.n)}, new OIt("r"), $1;
    Log += sprintf("value %y", h);
}
sub foldl_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-n");
    auto v = foldl ($1 + cast<*Obj>(o = p).n + ((o = NOTHING) ?? (p = NOTHING) ?? $2.n)), ("", new Obj("n1"),
        new Obj("n2"));
    Log += sprintf("value %y", v);
}
sub streaming_cast_assign_local() {
    *Obj o;
    *Obj p = new Obj("local-o");
    list r = takewhile (cast<*Obj>(o = p) ?? True) && ((o = NOTHING) ?? (p = NOTHING) ?? True), new OIt("o");
    Log += sprintf("size %d", r.size());
}

const Cases = (
    "cast_assign_local": \cast_assign_local(),
    "cast_assign_elem": \cast_assign_elem(),
    "cast_assign_new": \cast_assign_new(),
    "assign_local": \assign_local(),
    "cast_call": \cast_call(),
    "typed_list_cast_assign_local": \typed_list_cast_assign_local(),
    "hash_cast_assign_local": \hash_cast_assign_local(),
    "hash_cast_assign_elem": \hash_cast_assign_elem(),
    "hash_assign_local": \hash_assign_local(),
    "select_cast_assign_local": \select_cast_assign_local(),
    "select_cast_assign_elem": \select_cast_assign_elem(),
    "map_cast_assign_local": \map_cast_assign_local(),
    "hash_map_cast_assign_local": \hash_map_cast_assign_local(),
    "mapselect_expr_cast_assign_local": \mapselect_expr_cast_assign_local(),
    "hash_map_key_cast_assign_local": \hash_map_key_cast_assign_local(),
    "hash_mapselect_value_cast_assign_local": \hash_mapselect_value_cast_assign_local(),
    "foldl_cast_assign_local": \foldl_cast_assign_local(),
    "streaming_cast_assign_local": \streaming_cast_assign_local(),
);

# more than once, so that the JIT runs each function compiled after its first call, and tiered execution compiles it
for (int i = 0; i < 3; ++i) {
    foreach hash<auto> h in (Cases.pairIterator()) {
        Log = ();
        call_function(h.value);
        printf("%s: %s\n", h.key, Log.join("; "));
    }
}
