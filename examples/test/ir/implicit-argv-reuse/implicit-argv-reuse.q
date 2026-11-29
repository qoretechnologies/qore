%modern
# map, select, map-select, hash map and streaming operator bodies that read their implicit arguments at run time
# ($2, $$): the values that they see and the order in which the elements and the argument lists are released must
# be those of the AST interpreter, also when a body keeps $$, when operators are nested, when a body raises an
# exception, and when a streaming operator stops early; see implicit-argv-reuse.qtest (qore#5694)

hashdecl ArgvReuseHash {
    int a = 1;
}

hashdecl ArgvReuseAny {
    auto a;
}

#! the log of a case: the lines, the objects created and released, and the values that the bodies kept
class Log {
    public {
        list<string> lines;
        hash<string, int> created;
        hash<string, int> released;
        list kept = ();
    }

    add(string line) {
        lines += line;
    }
}

class Holder {
    public {
        Log log;
        string n;
    }

    constructor(Log l, string nn) {
        log = l;
        n = nn;
        log.created{n} = (log.created{n} ?? 0) + 1;
    }

    destructor() {
        log.add("released " + n);
        log.released{n} = (log.released{n} ?? 0) + 1;
    }
}

#! an iterator whose getValue() creates a new object, so that only the current element is alive
class It inherits AbstractIterator {
    public {
        Log log;
        int i = 0;
        int n;
    }

    constructor(Log l, int nn) {
        log = l;
        n = nn;
    }

    bool next() {
        ++i;
        return i <= n;
    }

    auto getValue() {
        return new Holder(log, "it" + i);
    }

    bool valid() {
        return i > 0 && i <= n;
    }
}

Holder sub fail_on(Holder h, string name) { if (h.n == name) { throw "BODY", h.n; } return h; }
#! keeps a value in the log; returns NOTHING
sub keep(Log log, auto v) { log.kept += v; }
#! a closure that returns the list given
code sub cap(*list a) { return *list sub () { return a; }; }
string sub names(auto v) {
    switch (v.typeCode()) {
        case NT_OBJECT: return v.n;
        case NT_LIST: return "[" + (map names($1), v).join(",") + "]";
        case NT_NOTHING: return "-";
    }
    return sprintf("%y", v);
}
list<string> sub inner(Holder h) { return map ($2 ?? (h.n + "/" + $1 + "/" + $#)), ("a", "b"); }

# a body keeps $$: each element's list stays the body's, with its element, and is independent of the others
sub keep_argv(Log log) {
    list r = map $$, new It(log, 3);
    log.add("kept " + names(r));
    r[0] += "x";
    log.add("changed " + names(r));
    remove r;
    log.add("after");
}
# code that the AST interpreter evaluates for the body keeps the thread's list itself ($$ in a new hash<>): the list
# is shared when its element ends, and stays the hash's with its element (copy-on-write)
sub keep_argv_shared(Log log) {
    list r = map new hash<ArgvReuseAny>(("a": $$)), new It(log, 3);
    log.add("kept " + names(map $1.a, r));
    r[0].a += "x";
    log.add("changed " + names(map $1.a, r));
    remove r;
    log.add("after");
}
# a body keeps $$ for one element only: the others are released at the end of their element
sub keep_some_argv(Log log) {
    list r = map ($1.n == "it2" ? $$ : $2), new It(log, 4);
    log.add("kept " + names(r));
    remove r;
    log.add("after");
}
# the lists that a body kept, and the lists of later elements
sub keep_then_reuse(Log log) {
    list r = map ($1.n == "it1" ? $$ : $2), new It(log, 2);
    log.add("first " + names(r));
    list r2 = map ($2 ?? $$.size()), new It(log, 2);
    log.add("second " + names(r2));
    remove r;
    log.add("after");
}
# nested maps: the outer body's arguments are intact after the inner map
sub nested(Log log) {
    list r = map ((map ($2 ?? ($1 + $#)), (10, 20)) + $$), new It(log, 2);
    log.add("nested " + names(r));
    remove r;
    log.add("after");
}
sub nested_keep(Log log) {
    list r = map ((map $$, (1, 2)) + $$), new It(log, 2);
    log.add("nested " + names(r));
    remove r;
    log.add("after");
}
sub nested_call(Log log) {
    list r = map ($2 ?? inner($1)), new It(log, 2);
    log.add("nested " + names(r));
    log.add("after");
}
# a body raises: the element is released and the arguments of the function are restored
sub raises_inner(Log log, ...) {
    try {
        list r = map ($2 ?? fail_on($1, "it2")), new It(log, 3);
        log.add("size " + r.size());
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err + " argv " + names(argv[1..]));
    }
    list r = map ($2 ?? $1.n + ":" + $#), new It(log, 2);
    log.add("again " + names(r) + " argv " + names(argv[1..]));
}
sub raises(Log log) { raises_inner(log, "a", "b"); log.add("after"); }
sub raises_kept(Log log) {
    try {
        list r = map (keep(log, $$) ?? fail_on($1, "it2")), new It(log, 3);
        log.add("size " + r.size());
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err);
    }
    log.add("kept " + names(log.kept));
    log.kept = ();
    log.add("after");
}
sub raises_no_handler_inner(Log log) {
    list r = map ($2 ?? fail_on($1, "it2")), new It(log, 3);
    log.add("size " + r.size());
}
sub raises_no_handler(Log log) {
    try {
        raises_no_handler_inner(log);
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err);
    }
    log.add("after");
}
# the temporaries of a body are released before its element
sub temps(Log log) {
    list r = map ($2 ?? new Holder(log, "t" + $#).n + "-" + $1.n), new It(log, 2);
    log.add("temps " + names(r));
    log.add("after");
}
sub temps_void(Log log) {
    map ($2 ?? new Holder(log, "t" + $#).n), new It(log, 2);
    log.add("after");
}
# streaming operators that stop early
sub stream_first(Log log) {
    auto x = (first ($2 ?? $1.n == "it2"), new It(log, 4));
    log.add("first " + names(x));
    remove x;
    log.add("after");
}
sub stream_any(Log log) { log.add("any " + (any ($2 ?? $1.n == "it2"), new It(log, 4))); log.add("after"); }
sub stream_all(Log log) { log.add("all " + (all ($2 ?? $1.n != "it2"), new It(log, 4))); log.add("after"); }
sub stream_count(Log log) { log.add("count " + (count ($2 ?? $1.n != "it2"), new It(log, 3))); log.add("after"); }
sub stream_takewhile(Log log) {
    list r = (takewhile ($2 ?? $1.n != "it3"), new It(log, 4));
    log.add("takewhile " + names(r));
    remove r;
    log.add("after");
}
sub stream_takeuntil(Log log) {
    list r = (takeuntil ($2 ?? $1.n == "it3"), new It(log, 4));
    log.add("takeuntil " + names(r));
    remove r;
    log.add("after");
}
sub stream_keep(Log log) {
    log.add("any " + (any (keep(log, $$) ?? $1.n == "it2"), new It(log, 4)));
    log.add("kept " + names(log.kept));
    log.kept = ();
    log.add("after");
}
# select drops elements, which are released at the end of their element
sub select_drop(Log log) {
    list r = select new It(log, 4), ($2 ?? ($1.n == "it2" || $1.n == "it4"));
    log.add("select " + names(r));
    remove r;
    log.add("after");
}
sub select_keep(Log log) {
    list r = select new It(log, 3), (keep(log, $$) ?? $1.n != "it2");
    log.add("select " + names(r) + " kept " + names(log.kept));
    remove r;
    log.kept = ();
    log.add("after");
}
sub map_select(Log log) {
    list r = map $$, new It(log, 3), ($2 ?? $1.n != "it2");
    log.add("map_select " + names(r));
    remove r;
    log.add("after");
}
sub hash_map(Log log) {
    hash h = map {($2 ?? $1.n): $$.size()}, new It(log, 2);
    log.add(sprintf("hash_map %y", h));
    log.add("after");
}
# a closure that a body created reads the body's $$ after the loop
sub closure(Log log) {
    list cls = map cap($$), new It(log, 2);
    log.add("closures made");
    log.add("closure " + names(map $1(), cls));
    remove cls;
    log.add("after");
}
# an element of NOTHING has no argument list
sub nothing_element(Log log) {
    log.add(sprintf("nothing %y", map (exists $$ ? $$.size() : "none"), (1, NOTHING, "x")));
    log.add(sprintf("nothing $1 %y", map ($2 ?? $1), (1, NOTHING, "x")));
    log.add("after");
}
# the list of each element takes its element whatever the type of the element before it (the compiled modes give the
# list the type of its element and the AST interpreter does not, so the types themselves are not compared)
sub list_type(Log log) {
    log.add(sprintf("values %y", map $$[0], (new hash<ArgvReuseHash>(), 1, "s", new hash<ArgvReuseHash>(), 2)));
    log.add(sprintf("kept %y", map $$, (new hash<ArgvReuseHash>(), 1)));
    log.add("after");
}
# typed sources
sub typed(Log log) {
    list<string> ls = ("a", "b", "c");
    log.add(sprintf("typed %y", map ($2 ?? $1 + $#), ls));
    log.add(sprintf("typed select %y", select ls, ($2 ?? $1 != "b")));
    log.add(sprintf("typed argv %y", map $$, ls));
    log.add("after");
}
# another thread uses lists of its own
sub thread(Log log) {
    Counter c(1);
    list tr;
    background sub () { tr = map ($2 ?? $1 * 2), (1, 2, 3); c.dec(); }();
    c.waitForZero();
    log.add(sprintf("thread %y", tr));
    log.add("after");
}

# re-entry while an element's argument list is released: the element's destructor (or that of a value inside it) runs
# operators whose bodies need the implicit arguments, which push and pop argument lists of their own, use the spare
# lists and save the current arguments (the list being released) while it is released
#! an object whose destructor runs a map, a select, a fold and a new hash<> body, and, with a depth, a map over objects
#! of its kind of the next depth, whose destructors run them in turn during the release of the destructor's own map
class Reenter {
    public {
        Log log;
        string n;
        int depth;
        bool throws;
    }

    constructor(Log l, string nn, int d = 0, bool t = False) {
        log = l;
        n = nn;
        depth = d;
        throws = t;
        log.created{n} = (log.created{n} ?? 0) + 1;
    }

    destructor() {
        list m = map ($2 ?? $1 * 2), (1, 2);
        list s = select (1, 2, 3), ($2 ?? $1) > 1;
        int f = foldl $1 + $2, (1, 2, 3);
        list h = map new hash<ArgvReuseHash>(("a": $1)), (3, 4);
        list d = depth
            ? map ($2 ?? $1.n), (new Reenter(log, n + "a", depth - 1), new Reenter(log, n + "b", depth - 1))
            : ();
        log.add(sprintf("released %s %y %y %d %y %y", n, m, s, f, (map $1.a, h), d));
        log.released{n} = (log.released{n} ?? 0) + 1;
        if (throws) {
            throw "DTOR", n;
        }
    }
}

#! an iterator whose getValue() creates a new Reenter object, or a hash holding one
class ReenterIt inherits AbstractIterator {
    public {
        Log log;
        string p;
        int i = 0;
        int n;
        int depth;
        bool in_hash;
        *string throw_on;
    }

    constructor(Log l, string pp, int nn, int d = 0, bool h = False, *string t) {
        log = l;
        p = pp;
        n = nn;
        depth = d;
        in_hash = h;
        throw_on = t;
    }

    bool next() {
        ++i;
        return i <= n;
    }

    auto getValue() {
        Reenter r(log, p + i, depth, throw_on == p + i);
        return in_hash ? {"o": r} : r;
    }

    bool valid() {
        return i > 0 && i <= n;
    }
}

string sub reenter_name(auto v) { return v.typeCode() == NT_HASH ? v.o.n : v.n; }
# the destructor of each element runs operators while the element's list is released (ir, jit: the list stays the
# thread's arguments during the release)
sub reenter_dtor(Log log) {
    list r = map ($2 ?? $1.n), new ReenterIt(log, "r", 2);
    log.add("reenter " + names(r));
    log.add("after");
}
# the destructor of a value inside the element
sub reenter_value(Log log) {
    list r = map ($2 ?? reenter_name($1)), new ReenterIt(log, "v", 2, 0, True);
    log.add("value " + names(r));
    log.add("after");
}
# depth 2: the destructor's own map releases elements whose destructors run operators
sub reenter_depth2(Log log) {
    list r = map ($2 ?? $1.n), new ReenterIt(log, "d", 1, 2);
    log.add("depth2 " + names(r));
    log.add("after");
}
# select, map-select and a streaming operator that release elements whose destructors run operators
sub reenter_select(Log log) {
    list r = select new ReenterIt(log, "s", 3), ($2 ?? $1.n != "s2");
    log.add("select " + (map $1.n, r).join(","));
    remove r;
    list r2 = map ($2 ?? $1.n), new ReenterIt(log, "ms", 2), ($2 ?? True);
    log.add("map_select " + names(r2));
    log.add("any " + (any ($2 ?? $1.n == "q2"), new ReenterIt(log, "q", 3)));
    log.add("after");
}
# a nested map and select in the body, at depth 2, whose elements' destructors run operators
sub reenter_nested(Log log) {
    list r = map (map ($2 ?? (select new ReenterIt(log, $1.n + "x", 2), ($2 ?? True)).size()),
        new ReenterIt(log, $1.n + "n", 2)), new ReenterIt(log, "o", 2);
    log.add("nested " + names(r));
    log.add("after");
}
#! five nested maps whose bodies all need the implicit arguments: five lists are in use at once, so the release of the
#! outermost one finds the 4 spare lists taken by the inner ones
list sub deep5(auto v) {
    return map ($2 ?? (map ($2 ?? (map ($2 ?? (map ($2 ?? (map ($2 ?? $1), ($1,))), ($1,))), ($1,))), ($1,))), (v,);
}
#! an object whose destructor runs deep5() while the list of the element that holds it is released, filling the spare
#! lists during the release
class PoolFiller {
    public {
        Log log;
        string n;
    }

    constructor(Log l, string nn) {
        log = l;
        n = nn;
        log.created{n} = (log.created{n} ?? 0) + 1;
    }

    destructor() {
        log.add(sprintf("released %s %y", n, deep5(n)));
        log.released{n} = (log.released{n} ?? 0) + 1;
    }
}
#! an iterator whose getValue() creates a new PoolFiller object, which is released at the end of its element
class PoolFillerIt inherits AbstractIterator {
    public {
        Log log;
        int i = 0;
        int n;
    }

    constructor(Log l, int nn) {
        log = l;
        n = nn;
    }

    bool next() {
        ++i;
        return i <= n;
    }

    auto getValue() {
        return new PoolFiller(log, "p" + i);
    }

    bool valid() {
        return i > 0 && i <= n;
    }
}
# the spare lists are full when a list is released: after five nested maps, and when the destructor of the element
# being released fills them
sub reenter_pool_full(Log log) {
    list r = map ($2 ?? (map ($2 ?? (map ($2 ?? (map ($2 ?? (map ($2 ?? $1.n), ($1,))), ($1,))), ($1,))), ($1,))),
        new ReenterIt(log, "f", 2);
    log.add("pool_full " + names(r));
    list r2 = map ($2 ?? $1.n), new PoolFillerIt(log, 2);
    log.add("pool_full2 " + names(r2));
    list r3 = map ($2 ?? deep5($#)), new ReenterIt(log, "h", 2);
    log.add("pool_full3 " + names(r3));
    log.add("after");
}
# the destructor of a released element raises an exception
sub reenter_dtor_raises(Log log) {
    try {
        list r = map ($2 ?? $1.n), new ReenterIt(log, "t", 3, 0, False, "t2");
        log.add("size " + r.size());
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err + " " + ex.desc);
    }
    list r = map ($2 ?? $1.n), new ReenterIt(log, "u", 2);
    log.add("again " + names(r));
    log.add("after");
}
# a thread that ends with spare lists (five nested maps) frees them with its thread data
sub thread_pool_exit(Log log) {
    Counter c(1);
    list tr;
    background sub () {
        tr = map (map (map (map (map ($2 ?? $1), (1,)), (1,)), (1,)), (1,)), (1, 2);
        c.dec();
    }();
    c.waitForZero();
    log.add(sprintf("thread %y", tr));
    log.add("after");
}

const Cases = (
    "keep_argv", "keep_argv_shared", "keep_some_argv", "keep_then_reuse", "nested", "nested_keep", "nested_call",
    "raises", "raises_kept", "raises_no_handler", "temps", "temps_void", "stream_first", "stream_any", "stream_all",
    "stream_count", "stream_takewhile", "stream_takeuntil", "stream_keep", "select_drop", "select_keep", "map_select",
    "hash_map", "closure", "nothing_element", "list_type", "typed", "thread", "reenter_dtor", "reenter_value",
    "reenter_depth2", "reenter_select", "reenter_nested", "reenter_pool_full", "reenter_dtor_raises",
    "thread_pool_exit",
);

#! runs a case and returns its line: the log, and every object that was not released exactly once when it returned
string sub run(string name) {
    Log log();
    call_function(name, log);
    list<string> errors;
    foreach string n in (keys log.created) {
        int released = log.released{n} ?? 0;
        if (released != log.created{n}) {
            errors += sprintf("%s created %d released %d", n, log.created{n}, released);
        }
    }
    string rv = sprintf("%s: %s", name, log.lines.join("; "));
    if (errors) {
        rv += " ERROR: " + errors.join(", ");
    }
    return rv;
}

sub main() {
    # every case runs more than once, so that the functions are compiled with tiered execution
    for (int i = 0; i < 3; ++i) {
        foreach string name in (ARGV ?: Cases) {
            printf("%s\n", run(name));
        }
    }
}

main();
