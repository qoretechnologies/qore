%modern
# foldl and foldr bodies that read their implicit arguments at run time ($3, $$, new hash<> with $1 and $2): the values
# that they see and the order in which the accumulators, the elements and the argument lists are released must be
# those of the AST interpreter, also when a body keeps $$, when operators are nested, when a body or a destructor
# raises an exception, and when destructors run operators while an argument list is released; see
# implicit-fold-argv.qtest (qore#5809)

hashdecl FoldArgvHash {
    auto a;
    auto b;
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
        string p;
        int i = 0;
        int n;
    }

    constructor(Log l, string pp, int nn) {
        log = l;
        p = pp;
        n = nn;
    }

    bool next() {
        ++i;
        return i <= n;
    }

    auto getValue() {
        return new Holder(log, p + i);
    }

    bool valid() {
        return i > 0 && i <= n;
    }
}

#! an object whose destructor runs folds, a map and a select whose bodies need the implicit arguments while the
#! argument list that held it is released; with a depth, its own fold is over objects of the next depth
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
        int f = foldl $1 + ($3 ?? 0) + $2, (1, 2, 3);
        int fr = foldr $1 + ($3 ?? 0) + $2, (1, 2, 3);
        int fh = foldl new hash<FoldArgvHash>(("a": $1, "b": $2)).a + $2, (1, 2, 3);
        list m = map ($2 ?? $1 * 2), (1, 2);
        list s = select (1, 2, 3), ($2 ?? $1) > 1;
        auto d = depth
            ? (foldl ($3 ?? $2), new ReenterIt(log, n, 3, depth - 1)).n
            : "";
        log.add(sprintf("released %s %d %d %d %y %y %y", n, f, fr, fh, m, s, d));
        log.released{n} = (log.released{n} ?? 0) + 1;
        if (throws) {
            throw "DTOR", n;
        }
    }
}

#! an iterator whose getValue() creates a new Reenter object
class ReenterIt inherits AbstractIterator {
    public {
        Log log;
        string p;
        int i = 0;
        int n;
        int depth;
        *string throw_on;
    }

    constructor(Log l, string pp, int nn, int d = 0, *string t) {
        log = l;
        p = pp;
        n = nn;
        depth = d;
        throw_on = t;
    }

    bool next() {
        ++i;
        return i <= n;
    }

    auto getValue() {
        return new Reenter(log, p + i, depth, throw_on == p + i);
    }

    bool valid() {
        return i > 0 && i <= n;
    }
}

Holder sub fail_on(Holder h, string name) { if (h.n == name) { throw "BODY", h.n; } return h; }
#! keeps a value in the log; returns NOTHING
sub keep(Log log, auto v) { log.kept += v; }
string sub names(auto v) {
    switch (v.typeCode()) {
        case NT_OBJECT: return v.n;
        case NT_LIST: return "[" + (map names($1), v).join(",") + "]";
        case NT_HASH: return "{" + (map $1.key + ":" + names($1.value), v.pairIterator()).join(",") + "}";
        case NT_NOTHING: return "-";
    }
    return sprintf("%y", v);
}

# the issue's fold, and foldr, over typed and untyped lists
sub basic(Log log) {
    list<int> li = (1, 2, 3, 4);
    list lu = (1, 2, 3, 4);
    log.add(sprintf("foldl %d %d", (foldl $1 + ($3 ?? 0) + $2, li), (foldl $1 + ($3 ?? 0) + $2, lu)));
    log.add(sprintf("foldr %d %d", (foldr $1 + ($3 ?? 0) + $2, li), (foldr $1 + ($3 ?? 0) + $2, lu)));
    log.add(sprintf("argv %y", (foldl $1 + $$.size() + $2, li)));
    log.add(sprintf("hash %y", (foldl new hash<FoldArgvHash>(("a": $1, "b": $2)).a + $2, li)));
    log.add("after");
}
# the accumulators and elements are released at the end of their element
sub accumulators(Log log) {
    auto r = foldl ($3 ?? new Holder(log, $1.n + "+" + $2.n)), new It(log, "a", 4);
    log.add("result " + names(r));
    remove r;
    auto r2 = foldr ($3 ?? new Holder(log, $1.n + "+" + $2.n)), (new Holder(log, "b1"), new Holder(log, "b2"),
        new Holder(log, "b3"));
    log.add("result " + names(r2));
    remove r2;
    log.add("after");
}
# a body keeps $$: the list stays the body's, with the accumulator and the element
sub keep_argv(Log log) {
    int r = foldl $1 + $2 + (keep(log, $$) ?? 0), (1, 2, 3);
    log.add(sprintf("kept %d %y", r, log.kept));
    log.kept = ();
    # code that the AST interpreter evaluates for the body keeps the thread's list itself: it is shared when its
    # element ends, and stays the hash's with the accumulator and the element (copy-on-write)
    auto r2 = foldl (keep(log, new hash<FoldArgvHash>(("a": $$))) ?? $2), new It(log, "h", 3);
    log.add("shared " + names(map $1.a, log.kept) + " " + names(r2));
    log.kept = ();
    remove r2;
    log.add("after");
}
# nested folds: the outer body's arguments are intact after the inner fold
sub nested(Log log) {
    int r = foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0) + $2, (10, 20)) + $$[1], (1, 2, 3);
    log.add(sprintf("nested %d", r));
    int r2 = foldl (keep(log, (foldl (keep(log, $$) ?? $1 + $2), (10, 20))) ?? $1 + $2 + $$.size()), (1, 2, 3);
    log.add(sprintf("nested_keep %d %y", r2, log.kept));
    log.kept = ();
    log.add("after");
}
# a body raises: the accumulator and the element are released and the arguments of the function are restored
sub raises_inner(Log log, ...) {
    try {
        auto r = foldl ($3 ?? fail_on($2, "r3")), new It(log, "r", 4);
        log.add("result " + names(r));
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err + " " + ex.desc + " argv " + names(argv[1..]));
    }
    int r = foldl $1 + ($3 ?? 0) + $2, (1, 2);
    log.add(sprintf("again %d argv %s", r, names(argv[1..])));
}
sub raises(Log log) { raises_inner(log, "a", "b"); log.add("after"); }
# with no handler in the function: the accumulator is released before the element, as by the AST interpreter, also
# when the exception leaves the function (qore#7930)
sub raises_no_handler_inner(Log log) {
    auto r = foldl ($3 ?? fail_on($2, "n2")), new It(log, "n", 3);
    log.add(names(r));
}
sub raises_no_handler(Log log) {
    try {
        raises_no_handler_inner(log);
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err);
    }
    log.add("after");
}
# re-entry while a list is released: the destructors of the accumulator and the element run operators
sub reenter(Log log) {
    auto r = foldl ($3 ?? $2), new ReenterIt(log, "e", 3);
    log.add("reenter " + r.n);
    remove r;
    log.add("after");
}
# depth 2: the destructor's own fold releases elements whose destructors run operators
sub reenter_depth2(Log log) {
    auto r = foldl ($3 ?? $2), new ReenterIt(log, "d", 2, 2);
    log.add("depth2 " + r.n);
    remove r;
    log.add("after");
}
# five nested folds: five lists are in use at once, so the release of the outermost one finds the 4 spare lists taken
sub pool_full(Log log) {
    int r = foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0)
        + (foldl $1 + ($3 ?? 0) + $2, (1, 2)), (1, 2)), (1, 2)), (1, 2)), (1, 2);
    log.add(sprintf("pool_full %d", r));
    auto r2 = foldl ($3 ?? $2), new ReenterIt(log, "p", 2);
    log.add("pool_full2 " + r2.n);
    remove r2;
    log.add("after");
}
# the destructor of a released element raises an exception
sub dtor_raises(Log log) {
    try {
        auto r = foldl ($3 ?? $2), new ReenterIt(log, "t", 3, 0, "t2");
        log.add("result " + r.n);
    } catch (hash<ExceptionInfo> ex) {
        log.add("catch " + ex.err + " " + ex.desc);
    }
    int r = foldl $1 + ($3 ?? 0) + $2, (1, 2, 3);
    log.add(sprintf("again %d", r));
    log.add("after");
}
# a thread that ends with spare lists frees them with its thread data
sub thread(Log log) {
    Counter c(1);
    int tr;
    background sub () {
        tr = foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0) + (foldl $1 + ($3 ?? 0)
            + (foldl $1 + ($3 ?? 0) + $2, (1, 2)), (1, 2)), (1, 2)), (1, 2)), (1, 2);
        c.dec();
    }();
    c.waitForZero();
    log.add(sprintf("thread %d", tr));
    log.add("after");
}
# a hash map, whose implicit arguments are those of a map (qore#5694)
sub hash_map(Log log) {
    hash h = map {$1: $2 ?? 1}, ("a", "b");
    log.add(sprintf("hash_map %y", h));
    log.add("after");
}

const Cases = (
    "basic", "accumulators", "keep_argv", "nested", "raises", "raises_no_handler", "reenter", "reenter_depth2",
    "pool_full", "dtor_raises", "thread", "hash_map",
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
