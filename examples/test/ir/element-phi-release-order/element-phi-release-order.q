%modern
# functional operators over iterators whose code reads the element through a Phi (($2 ?? $1).n, $1 ?: x): the element
# must be released when the AST interpreter releases it, before the next element is taken, or with the input of a
# fused pipeline's map stage; see element-phi-release-order.qtest (qore#8048).  Each case logs the creation and the
# release of every object and prints one line

our list<string> log;

class H {
    public {
        string n;
    }

    constructor(string nn) {
        n = nn;
    }

    destructor() {
        log += "rel " + n;
    }
}

#! an iterator whose getValue() creates a new object, so that only the iteration holds the element
class It inherits AbstractIterator {
    public {
        int i = 0;
        string p;
        int count;
    }

    constructor(string pp, int c = 3) {
        p = pp;
        count = c;
    }

    bool next() {
        ++i;
        return i <= count;
    }

    auto getValue() {
        log += "new " + p + i;
        return new H(p + i);
    }

    bool valid() {
        return i > 0 && i <= count;
    }
}

bool sub t() {
    return True;
}

auto sub use(string s) {
    log += "use " + s;
    return s;
}

# map, select, map with a condition and hash map over an iterator: the Phi is released before the next element
auto sub map_coalesce() { return map ($2 ?? $1).n, new It("a"); }
auto sub map_elvis() { return map ($1 ?: NOTHING).n, new It("b"); }
auto sub map_nested() { return map ($2 ?? ($3 ?? $1)).n, new It("c"); }
auto sub map_twice() { return map ($2 ?? $1).n + ($2 ?? $1).n, new It("d"); }
auto sub map_index() { return map ($2 ?? $1).n + $#, new It("e"); }
auto sub map_branch() { bool b = t(); return map (b ? ($2 ?? $1).n : "-"), new It("f"); }
auto sub map_void() { map ($2 ?? $1).n, new It("g"); return "void"; }
auto sub select_reject() { return select new It("h"), ($2 ?? $1).n == "x"; }
auto sub select_accept() { list<auto> l = select new It("i"), ($2 ?? $1).n != "i2"; return map $1.n, l; }
auto sub select_index() { return select new It("j"), ($2 ?? $1).n == "x" || $# < 0; }
auto sub mapsel_expr() { return map ($2 ?? $1).n, new It("k"), $1.n != "k2"; }
auto sub mapsel_pred() { return map $1.n, new It("l"), ($2 ?? $1).n != "l2"; }
auto sub hmap_key() { return map {($2 ?? $1).n: 1}, new It("m"); }
auto sub hmap_value() { return map {$1.n: ($2 ?? $1).n}, new It("n"); }
auto sub hmap_select() { return map {($2 ?? $1).n: 1}, new It("o"), ($2 ?? $1).n != "o2"; }
auto sub any_pred() { return (any ($2 ?? $1).n == "x", new It("p")); }
auto sub all_pred() { return (all ($2 ?? $1).n != "x", new It("q")); }
auto sub count_pred() { return (count ($2 ?? $1).n != "r2", new It("r")); }
auto sub first_pred() { auto v = (first ($2 ?? $1).n == "s2", new It("s")); return v.n; }
auto sub takewhile_pred() { return map $1.n, (takewhile ($2 ?? $1).n != "t3", new It("t")); }
# fused pipelines: the Phi of a map stage is released with the stage's input, the others before the next element
auto sub pipe_map_map() { return map use($1), (map ($2 ?? $1).n, new It("u")); }
auto sub pipe_map_select() { return map use($1.n), (select new It("v"), ($2 ?? $1).n != "v2"); }
auto sub pipe_select_map() { return select (map ($2 ?? $1).n, new It("w")), use($1) != "w2"; }
auto sub pipe_root_phi() { return map use(($2 ?? $1).n), (select new It("x"), $1.n != "x2"); }
auto sub pipe_mapsel() { return map use($1), (map ($2 ?? $1).n, new It("y"), ($2 ?? $1).n != "y2"); }
auto sub pipe_foldl() { return foldl $1 + $2, (map ($2 ?? $1).n, new It("z")); }
auto sub pipe_take() { return (take 2, (map ($2 ?? $1).n, new It("aa"))); }
auto sub pipe_branch() { bool b = t(); return map use($1), (map (b ? ($2 ?? $1).n : "-"), new It("ab")); }
auto sub foreach_map() {
    list<string> r;
    foreach string s in (map ($2 ?? $1).n, new It("ac")) {
        r += use(s);
    }
    return r;
}
auto sub foreach_select() {
    list<string> r;
    foreach H h in (select new It("ad"), ($2 ?? $1).n != "ad2") {
        r += use(h.n);
    }
    return r;
}
# a list holds its elements: they are released with the list, after the operator, as before
auto sub list_temp() { return map ($2 ?? $1).n, (new H("ae1"), new H("ae2")); }
auto sub list_typed() { list<H> l = (new H("af1"), new H("af2")); auto r = map ($2 ?? $1).n, l; remove l; return r; }
auto sub list_select() { list<H> l = (new H("ag1"), new H("ag2")); auto r = select l, ($2 ?? $1).n == "x"; remove l; return r; }
# the element read directly, without a Phi, as before
auto sub map_plain() { return map $1.n, new It("ah"); }

const Cases = (
    "map_coalesce", "map_elvis", "map_nested", "map_twice", "map_index", "map_branch", "map_void", "select_reject",
    "select_accept", "select_index", "mapsel_expr", "mapsel_pred", "hmap_key", "hmap_value", "hmap_select",
    "any_pred", "all_pred", "count_pred", "first_pred", "takewhile_pred", "pipe_map_map", "pipe_map_select",
    "pipe_select_map", "pipe_root_phi", "pipe_mapsel", "pipe_foldl", "pipe_take", "pipe_branch", "foreach_map",
    "foreach_select", "list_temp", "list_typed", "list_select", "map_plain",
);

# every case runs three times, so that tiered execution compiles it
for (int i = 0; i < 3; ++i) {
    foreach string c in (Cases) {
        log = ();
        auto v = call_function(c);
        printf("%s: %s; value %y\n", c, log.join("; "), v);
    }
}
