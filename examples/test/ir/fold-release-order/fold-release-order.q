%modern
%allow-debugger
%allow-weak-references
# operators whose body raises an exception, with and without a handler in the function: the order in which their
# accumulators, elements and sources are released must be that of the AST interpreter; see fold-release-order-*.qtest
# (qore#7930, qore#7976, qore#7974, qore#8006, qore#8050, qore#8076, qore#8095, qore#8096), and folds whose expression
# gives the accumulator through a Phi on the normal path (qore#8075), and operators whose predicate is a Phi that can
# only give the element (qore#8242).  With the argument "debug", the cases run with a debugger attached, so that the
# functions of an AOT executable run their debug IR, the frames hold the values of their
# returns, and the debugger dismisses the DIVISION-BY-ZERO of foldl_dismiss (the statement is left, and the function
# goes on after it)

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
        if (n =~ /throw/) {
            throw "DTOR";
        }
    }

    #! returns the name, or raises an exception if it is \a name: a method called on a temporary
    string raise(string name) {
        if (n == name) {
            throw "BODY";
        }
        return n;
    }

    #! returns the object itself: a predicate whose value is a new reference to its element
    H me() {
        return self;
    }
}

#! an iterator whose getValue() creates a new object, so that only the current element is alive
class It inherits AbstractIterator {
    public {
        int i = 0;
        string p;
        int max;
    }

    constructor(string pp, int m = 3) {
        p = pp;
        max = m;
    }

    bool next() {
        ++i;
        return i <= max;
    }

    auto getValue() {
        return new H(p + i);
    }

    bool valid() {
        return i > 0 && i <= max;
    }
}

H sub f(H h, string name) { if (h.n == name) { throw "BODY"; } return h; }
H sub g(string a, string b, string name) { if (b == name) { throw "BODY"; } return new H(a + "+" + b); }
H sub g2(H a, H b, string name) { if (b.n == name) { throw "BODY"; } return new H(a.n + "+" + b.n); }
bool sub b(H h, string name) { if (h.n == name) { throw "BODY"; } return True; }
list<H> sub hl(string p) { return (new H(p + "1"), new H(p + "2"), new H(p + "3")); }
auto sub ahl(string p) { return hl(p); }

# no handler in the function: the exception leaves it
sub foldl_it() { auto r = foldl f($2, "a2"), new It("a"); }
sub foldl_it_ctx() { auto r = foldl ($3 ?? f($2, "b2")), new It("b"); }
sub foldl_list() { auto r = foldl f($2, "c2"), ahl("c"); }
sub foldl_tlist() { auto r = foldl f($2, "d2"), hl("d"); }
sub foldl_acc() { auto r = foldl f(new H($1.n + "+" + $2.n), "e1+e2+e3"), new It("e"); }
sub foldl_acc_list() { auto r = foldl f(new H($1.n + "+" + $2.n), "x1+x2+x3"), ahl("x"); }
sub foldl_acc_tlist() { auto r = foldl f(new H($1.n + "+" + $2.n), "y1+y2+y3"), hl("y"); }
sub foldl_first() { auto r = foldl f($2, "z2"), new It("z", 2); }
sub foldr_list() { auto r = foldr f($2, "g2"), ahl("g"); }
sub foldr_acc() { auto r = foldr f(new H($1.n + "+" + $2.n), "h3+h2+h1"), ahl("h"); }
sub map_it() { list r = map f($1, "i2"), new It("i"); }
sub map_it_ctx() { list r = map ($2 ?? f($1, "j2")), new It("j"); }
sub map_list() { list r = map f($1, "k2"), ahl("k"); }
sub map_new() { list r = map f(new H($1.n + "x"), "l2x"), new It("l"); }
sub select_it() { list r = select new It("m"), b($1, "m2"); }
sub map_select_it() { list r = map f($1, "n3"), new It("n"), b($1, "n9"); }
sub hmap_it() { hash r = map {$1.n: f($1, "o2")}, new It("o"); }
sub take_it() { list r = (takewhile b($1, "p2"), new It("p")); }
sub foreach_it() { foreach H h in (new It("q")) { f(h, "q2"); } }
# a handler in the function
sub foldl_it_handler() {
    try {
        auto r = foldl f($2, "r2"), new It("r");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub foldl_acc_handler() {
    try {
        auto r = foldl f(new H($1.n + "+" + $2.n), "s1+s2+s3"), new It("s");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# the normal path
sub foldl_it_normal() { auto r = foldl new H($1.n + "+" + $2.n), new It("t"); log += "result " + r.n; }
# the accumulator and the element given to a call, which raises
sub foldl_args() { auto r = foldl g2($1, $2, "u3"), new It("u"); }
string sub foldl_names(It i) { return foldl $1 + "+" + $2, (map $1.n, i); }
# nested folds: the inner one raises, then the outer one (whose inner fold gives a string)
sub foldl_nested() { auto r = foldl g($1.n, (foldl g($1.n, $2.n, "v3"), new It("v")).n, "none"), new It("w"); }
sub foldl_nested_outer() { auto r = foldl g($1.n, foldl_names(new It("aa")), "aa1+aa2+aa3"), new It("ab"); }
# a fold that raises in the second iteration of a loop
sub foldl_loop() {
    for (int i = 0; i < 2; ++i) {
        string name = i ? "ac13" : "none";
        auto r = foldl g($1.n, $2.n, name), new It("ac" + i);
    }
}
# a raise after a loop that a fold's statement left with break, and after a fold
sub foldl_break() { while (True) { auto r = foldl g($1.n, $2.n, "none"), new It("ad"); break; } throw "AFTER"; }
sub foldl_after() { auto r = foldl g($1.n, $2.n, "none"), new It("ae"); throw "AFTER"; }
# a handler around the fold that rethrows, and a handler after the fold only
sub foldl_rethrow() {
    try {
        auto r = foldl g($1.n, $2.n, "af3"), new It("af");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
        rethrow;
    }
}
sub foldl_handler_after() {
    auto r = foldl g($1.n, $2.n, "ag3"), new It("ag");
    try {
        log += "not reached";
    } catch (hash<ExceptionInfo> ex) {
    }
}
# a fold in a destructor
class D {
    destructor() {
        auto r = foldl g($1.n, $2.n, "ah3"), new It("ah");
    }
}
sub foldl_dtor() { { D d(); } }
# the accumulator with the implicit argument list
sub foldl_acc_ctx() { auto r = foldl ($3 ?? g($1.n, $2.n, "ai3")), new It("ai"); }
#! an iterator whose next() raises once it has given two elements
class NextIt inherits It {
    constructor(string pp) : It(pp) {
    }

    bool next() {
        if (i == 2) {
            throw "NEXT";
        }
        return It::next();
    }
}
# the iterator's next() raises
sub foldl_next() { auto r = foldl g($1.n, $2.n, "none"), new NextIt("aj"); }
#! an iterator whose release is logged: the source of a fold that is a temporary of the statement
class LIt inherits It {
    constructor(string pp, int m = 2) : It(pp, m) {
    }

    destructor() {
        log += "rel iterator " + p;
    }
}
# the temporaries of a fold's expression, which the AST interpreter releases before the fold's accumulator and
# element when the expression raises with no handler in the function (qore#7976): the source of an inner fold
sub foldl_inner_src() { auto r = foldl g($1.n, (foldl g($1.n, $2.n, "fa2"), new LIt("fa")).n, "none"), new LIt("fb"); }
# the value of an inner fold, a temporary receiver, when the outer fold's call raises
sub foldl_recv() {
    auto r = foldl g($1.n, (foldl g($1.n, $2.n, "none"), new LIt("ga")).n, "ga1+ga2"), new LIt("gb");
}
# a temporary whose method raises
sub foldl_recv_method() { auto r = foldl g($1.n, new H("t" + $2.n).raise("tgc2"), "none"), new LIt("gc"); }
# the value of an inner fold whose method raises
sub foldl_recv_inner() {
    auto r = foldl g($1.n, (foldl g($1.n, $2.n, "none"), new LIt("bf")).raise("bf1+bf2"), "none"), new LIt("bg");
}
# temporaries in the arguments of a call that a method of one of them interrupts
sub foldl_call_temps() {
    auto r = foldl g(new H("a" + $2.n).n, new H("b" + $2.n).raise("bbh2"), "none"), new LIt("bh");
}
# folds nested three deep, the innermost raising
sub foldl_nested3() {
    auto r = foldl g($1.n, (foldl g($1.n, (foldl g($1.n, $2.n, "bk2"), new LIt("bk")).n, "none"), new LIt("bj")).n,
        "none"), new LIt("bi");
}
# an inner fold that raises in the second iteration of a loop
sub foldl_inner_loop() {
    for (int i = 0; i < 2; ++i) {
        auto r = foldl g($1.n, (foldl g($1.n, $2.n, i ? "bl12" : "none"), new LIt("bl" + i)).n, "none"),
            new LIt("bm" + i);
    }
}
# a handler in the function
sub foldl_inner_handler() {
    try {
        auto r = foldl g($1.n, (foldl g($1.n, $2.n, "bn2"), new LIt("bn")).n, "none"), new LIt("bo");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub foldl_recv_handler() {
    try {
        auto r = foldl g($1.n, new H("t" + $2.n).raise("tbp2"), "none"), new LIt("bp");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# a map in a fold's expression whose temporary raises
sub foldl_map_recv() {
    auto r = foldl g($1.n, (map new H("t" + $1.n).raise("tbq2"), new LIt("bq")).join(","), "none"), new LIt("br");
}
# the normal path
sub foldl_inner_normal() {
    auto r = foldl g($1.n, (foldl g($1.n, $2.n, "none"), new LIt("bs")).n, "none"), new LIt("bt");
    log += "result " + r.n;
}
# a map and a select in a fold's expression that raise: their partial results, temporaries of the fold's expression,
# are released before the fold's values (qore#7976)
sub foldl_map_part() {
    auto r = foldl g($1.n, sprintf("%d", (map f($1, "cu2"), new LIt("cu")).size()), "none"), new LIt("cv");
}
sub foldl_select_part() {
    auto r = foldl g($1.n, sprintf("%d", (select new LIt("cw"), b($1, "cw2")).size()), "none"), new LIt("cx");
}
sub foldl_map_part_nested() {
    auto r = foldl g($1.n, sprintf("%d", (map f($1, "ecy2"), (map new H("e" + $1.n), new LIt("cy"))).size()),
        "none"), new LIt("cz");
}
sub foldl_map_list() {
    auto r = foldl g($1.n, sprintf("%d", (map f($1, "da2"), hl("da")).size()), "none"), new LIt("db");
}
sub foldl_select_list() {
    auto r = foldl g($1.n, sprintf("%d", (select hl("dc"), b($1, "dc2")).size()), "none"), new LIt("dd");
}
sub foldl_map_new() {
    auto r = foldl g($1.n, sprintf("%d", (map f(new H("n" + $1), "n2"), (1, 2, 3)).size()), "none"), new LIt("de");
}
# the accumulator's destructor raises while the exception leaves the function
sub foldl_dtor_raises() { auto r = foldl f($2, "throw2"), new It("throw"); }
sub foldl_acc_dtor_raises() { auto r = foldl f(new H($2.n + "throw"), "ao2throw"), new It("ao"); }
# a fold in the body of a foreach statement
sub foldl_in_foreach() {
    foreach H h in (new It("ap", 2)) {
        string name = (h.n == "ap2") ? "aq2" : "none";
        auto r = foldl g($1.n, $2.n, name), new It("aq");
    }
}
# a fold that is a function's return value, and a call's argument
H sub foldl_ret_inner() { return foldl f($2, "ar2"), new It("ar"); }
sub foldl_ret() { H h = foldl_ret_inner(); }
sub foldl_arg() { f((foldl f($2, "as2"), new It("as")), "none"); }
# two maps around a fold that raises: their iterators are released after the fold's, the inner one first
sub foldl_in_maps() {
    list r = map (map (foldl g($1.n, $2.n, "au3"), new It("au")), new It("av", 2)), new It("aw", 2);
}
# the sources of operators around a fold that raises, temporaries of the statement, released with their operators'
# iterators, innermost first (qore#7930, qore#7976): iterators, lists, three maps, values of an outer map's expression
# and a handler in the function
sub foldl_in_maps_iters() {
    list r = map (map (foldl g($1.n, $2.n, "fc3"), new LIt("fc", 3)), new LIt("fd", 2)), new LIt("fe", 2);
}
sub foldl_in_maps_lists() {
    list r = map (map (foldl g($1.n, $2.n, "fg3"), new LIt("fg", 3)), hl("fh")), hl("fi");
}
sub foldl_in_maps3() {
    list r = map (map (map (foldl g($1.n, $2.n, "fj3"), new LIt("fj", 3)), new LIt("fk", 2)), new LIt("fl", 2)),
        new LIt("fm", 2);
}
sub foldl_in_maps_new() {
    list r = map (map (foldl g($1.n, $2.n, "fn3"), new LIt("fn", 3)), new LIt("fo" + $1.n, 1)), new LIt("fp", 1);
}
sub foldl_in_maps_handler() {
    try {
        list r = map (map (foldl g($1.n, $2.n, "fq3"), new LIt("fq", 3)), new LIt("fr", 2)), new LIt("fs", 2);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# three operators around a fold that raises (two maps and a select)
sub foldl_in_three() {
    list r = map (select (map (foldl g($1.n, $2.n, "bc3"), new It("bc")), new It("bd", 2)), $1), new It("be", 2);
}
# a weak reference and locals as the fold's values ($1 and $2)
sub foldl_weak() {
    H s1 = new H("ax1");
    H w;
    w := s1;
    auto r = foldl f($2, "ax2"), (w, new H("ax2"));
}
sub foldl_locals() {
    H l1 = new H("ay1");
    H l2 = new H("ay2");
    auto r = foldl f($2, "ay2"), (l1, l2);
}
#! an iterator whose next() raises before it gives an element
class FirstIt inherits It {
    constructor(string pp) : It(pp) {
    }

    bool next() {
        throw "NEXT";
    }
}
# the iterator raises before the fold gets its first element
sub foldl_before_first() { auto r = foldl g($1.n, $2.n, "none"), new FirstIt("az"); }
# the function's only handlers are on_error and on_exit
sub foldl_on_error() {
    on_error log += "on_error";
    auto r = foldl f($2, "ba2"), new It("ba");
}
sub foldl_on_exit() {
    on_exit log += "on_exit";
    auto r = foldl f($2, "bb2"), new It("bb");
}
# a fold over a fused pipeline (map and select stages over an iterator) whose expression or stage raises, with and
# without a handler in the function, and on the normal path: the fold's element, the value of its last stage, is
# released when the fold's expression has given the next accumulator, and the frame's exit releases the accumulator
# and then the element before the iterator (qore#7974)
H sub m(H h, string name) { if (h.n == name) { throw "STAGE"; } return new H(h.n + "x"); }
sub pf_map() { auto r = foldl g($1.n, $2.n, "pa2x"), (map new H($1.n + "x"), new It("pa")); }
sub pf_map3() { auto r = foldl g($1.n, $2.n, "pb3x"), (map new H($1.n + "x"), new It("pb")); }
sub pf_stage() { auto r = foldl g($1.n, $2.n, "none"), (map m($1, "pc3"), new It("pc")); }
sub pf_stage2() { auto r = foldl g($1.n, $2.n, "none"), (map m($1, "pd2"), new It("pd")); }
sub pf_sel() { auto r = foldl g($1.n, $2.n, "none"), (select new It("pe"), b($1, "pe3")); }
sub pf_sel_fold() { auto r = foldl g($1.n, $2.n, "pf3"), (select new It("pf"), b($1, "none")); }
# the first element is the accumulator: the element itself ($2), and given to a call with the accumulator
sub pf_first() { auto r = foldl f($2, "pg2x"), (map new H($1.n + "x"), new It("pg")); }
sub pf_first3() { auto r = foldl f($2, "ph3x"), (map new H($1.n + "x"), new It("ph")); }
sub pf_coalesce() { auto r = foldl ($1 ?? f($2, "none")), (map m($1, "pi2"), new It("pi")); }
sub pf_args() { auto r = foldl g2($1, $2, "pj3x"), (map new H($1.n + "x"), new It("pj")); }
sub pf_args_stage() { auto r = foldl g2($1, $2, "none"), (map m($1, "pk3"), new It("pk")); }
# two and three map stages, a map before and after a select
sub pf_two_maps() { auto r = foldl g($1.n, $2.n, "pl2xx"), (map m($1, "none"), (map m($1, "none"), new It("pl"))); }
sub pf_two_maps_inner() {
    auto r = foldl g($1.n, $2.n, "none"), (map m($1, "none"), (map m($1, "pm2"), new It("pm")));
}
sub pf_two_maps_outer() {
    auto r = foldl g($1.n, $2.n, "none"), (map m($1, "pn3x"), (map m($1, "none"), new It("pn")));
}
sub pf_three_maps() {
    auto r = foldl g($1.n, $2.n, "po3xxx"), (map m($1, "none"), (map m($1, "none"), (map m($1, "none"),
        new It("po"))));
}
sub pf_sel_map() { auto r = foldl g($1.n, $2.n, "pp3x"), (map m($1, "none"), (select new It("pp"), b($1, "none"))); }
sub pf_sel_map_stage() {
    auto r = foldl g($1.n, $2.n, "none"), (map m($1, "pq3"), (select new It("pq"), b($1, "none")));
}
sub pf_map_sel() { auto r = foldl g($1.n, $2.n, "pr3x"), (select (map m($1, "none"), new It("pr")), b($1, "none")); }
sub pf_map_sel_stage() {
    auto r = foldl g($1.n, $2.n, "none"), (select (map m($1, "none"), new It("ps")), b($1, "ps3x"));
}
sub pf_map_sel_map() {
    auto r = foldl g($1.n, $2.n, "pt3xx"), (map m($1, "none"), (select (map m($1, "none"), new It("pt")),
        b($1, "none")));
}
# a select that skips an element
sub pf_sel_skip() {
    auto r = foldl g($1.n, $2.n, "pu3x"), (map m($1, "none"), (select new It("pu"), $1.n != "pu2"));
}
# two selects, a takewhile, a map with a select expression and a take stage
sub pf_two_sels() {
    auto r = foldl g($1.n, $2.n, "none"), (select (select new It("py"), b($1, "none")), b($1, "py3"));
}
sub pf_takewhile() { auto r = foldl g($1.n, $2.n, "none"), (takewhile b($1, "pz3"), new It("pz")); }
sub pf_takewhile_map() {
    auto r = foldl g($1.n, $2.n, "qg3x"), (takewhile b($1, "none"), (map m($1, "none"), new It("qg")));
}
sub pf_map_select() { auto r = foldl g($1.n, $2.n, "none"), (map m($1, "none"), new It("qh"), b($1, "qh3")); }
sub pf_map_select_fold() { auto r = foldl g($1.n, $2.n, "qi3x"), (map m($1, "none"), new It("qi"), b($1, "none")); }
sub pf_take() { auto r = foldl g($1.n, $2.n, "qj2x"), (map m($1, "none"), (take 2, new It("qj"))); }
# a fold over a select whose predicate raises in the second iteration of a loop
sub pf_sel_loop() {
    for (int i = 0; i < 2; ++i) {
        auto r = foldl g($1.n, $2.n, "none"), (select new It("qk" + i), b($1, i ? "qk12" : "none"));
    }
}
# a select whose predicate raises with a temporary of its own, with and without a handler, and folds whose predicate
# or expression raises an exception that the debugger dismisses (see foldl_dismiss)
sub pf_sel_temp() {
    auto r = foldl g($1.n, $2.n, "none"), (select new It("ql"), new H("t" + $1.n).raise("tql3") != "");
}
sub pf_sel_temp_handler() {
    try {
        auto r = foldl g($1.n, $2.n, "none"), (select new It("qm"), new H("t" + $1.n).raise("tqm3") != "");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub pf_sel_nested() {
    auto r = foldl g($1.n, $2.n, "none"), (select new It("qr"),
        (map ($1.n == "qr2" ? g("x", "y", "y") : $1), ($1,)).size() > 0);
}
sub pf_sel_dismiss() {
    int zero = 0;
    auto r = foldl g($1.n, $2.n, "none"), (select new It("qn"), $1.n == "qn2" ? (1 / zero) : 1);
    log += "after";
}
sub pf_sel_map_dismiss() {
    int zero = 0;
    auto r = foldl g($1.n, $2.n, "none"), (select (map new H($1.n + "x"), new It("qo")),
        $1.n == "qo2x" ? (1 / zero) : 1);
    log += "after";
}
sub pf_sel_fold_dismiss() {
    int zero = 0;
    auto r = foldl ($2.n == "qp2" ? (1 / zero) : $2), (select new It("qp"), True);
    log += "after";
}
sub pf_map_fold_dismiss() {
    int zero = 0;
    auto r = foldl ($2.n == "qq2x" ? (1 / zero) : $2), (map new H($1.n + "x"), new It("qq"));
    log += "after";
}
# values read from locals: a map stage that gives a local, and one that a select's predicate assigns
sub pf_local() {
    H l = new H("pv");
    auto r = foldl g($1.n, $2.n, "pv"), (map l, new It("pw"));
}
sub pf_local_assigned() {
    H l;
    auto r = foldl g($1.n, $2.n, "px2x"), (map l, (select new It("px"), b(l = new H($1.n + "x"), "none")));
}
# nested: a fold over a pipeline in the expression of a fold over a pipeline, and in a map
sub pf_nested() {
    auto r = foldl g($1.n, (foldl g($1.n, $2.n, "qa2x"), (map new H($1.n + "x"), new LIt("qa"))).n, "none"),
        (map new H($1.n + "y"), new LIt("qb"));
}
sub pf_nested_outer() {
    auto r = foldl g($1.n, (foldl g($1.n, $2.n, "none"), (map new H($1.n + "x"), new LIt("qc"))).n, "qc1x+qc2x"),
        (map new H($1.n + "y"), new LIt("qd"));
}
sub pf_in_map() {
    list r = map (foldl g($1.n, $2.n, "qe3x"), (map new H($1.n + "x"), new LIt("qe", 3))), new LIt("qf", 2);
}
# a handler in the function
sub pf_map_handler() {
    try {
        auto r = foldl g($1.n, $2.n, "ra2x"), (map new H($1.n + "x"), new It("ra"));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub pf_stage_handler() {
    try {
        auto r = foldl g($1.n, $2.n, "none"), (map m($1, "rb3"), new It("rb"));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub pf_sel_handler() {
    try {
        auto r = foldl g($1.n, $2.n, "none"), (select new It("rc"), b($1, "rc3"));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub pf_first_handler() {
    try {
        auto r = foldl f($2, "rd2x"), (map new H($1.n + "x"), new It("rd"));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub pf_two_maps_handler() {
    try {
        auto r = foldl g($1.n, $2.n, "none"), (map m($1, "re3x"), (map m($1, "none"), new It("re")));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# the normal path
sub pf_normal() {
    auto r = foldl g($1.n, $2.n, "none"), (map new H($1.n + "x"), new It("sa"));
    log += "result " + r.n;
}
sub pf_normal_first() { auto r = foldl $2, (map new H($1.n + "x"), new It("sb")); log += "result " + r.n; }
sub pf_normal_add() {
    auto r = foldl new H($1.n + "+" + $2.n), (map new H($1.n + "x"), new It("sc"));
    log += "result " + r.n;
}
sub pf_normal_two_maps() {
    auto r = foldl g($1.n, $2.n, "none"), (map m($1, "none"), (map m($1, "none"), new It("sd")));
    log += "result " + r.n;
}
sub pf_normal_sel_map() {
    auto r = foldl g($1.n, $2.n, "none"), (map m($1, "none"), (select new It("se"), $1.n != "se2"));
    log += "result " + r.n;
}
sub pf_normal_local() {
    H l = new H("so");
    for (int i = 0; i < 2; ++i) {
        auto r = foldl g($1.n, $2.n, "none"), (map l, new It("sp" + i));
        log += "result " + r.n;
    }
}
sub pf_normal_sel() {
    auto r = foldl g($1.n, $2.n, "none"), (select new It("sf"), b($1, "none"));
    log += "result " + r.n;
}
# select, map-select and hash map-select whose body or predicate reads $2 (the implicit arguments, which makes
# the operator push its element as the argument list) and raises, with and without a handler in the function,
# over iterators and typed lists, nested, and with elements whose destructors print: the element is released
# before the partial result and the source, as the AST interpreter unwinds the operator, also when the Phi of a
# predicate (($2 ?? $1).n) gave it (qore#8006)
class PH {
    public {
        string n;
    }
    constructor(string nn) {
        n = nn;
    }
    destructor() {
        printf("  dtor %s\n", n);
        log += "rel " + n;
    }
}
class PIt inherits It {
    constructor(string pp, int m = 3) : It(pp, m) {
    }
    auto getValue() {
        return new PH(p + i);
    }
}
PH sub pf(PH h, string name) { if (h.n == name) { throw "BODY"; } return h; }

sub sx_sel() { list r = select new It("sa", 4), ($2 ?? f($1, "sa3")).n != ""; }
sub sx_sel_list() { list r = select hl("sb"), ($2 ?? f($1, "sb2")).n != ""; }
sub sx_sel_lit() { list r = select new LIt("sq", 4), ($2 ?? f($1, "sq3")).n != ""; }
sub sx_msel_body() { list r = map ($2 ?? f($1, "sc3")), new It("sc", 4), b($1, "none"); }
sub sx_msel_pred() { list r = map $1, new It("sd", 4), ($2 ?? f($1, "sd3")).n != ""; }
sub sx_msel_both() { list r = map ($2 ?? f($1, "se3")), new It("se", 4), ($2 ?? $1).n != ""; }
sub sx_msel_new() { list r = map ($2 ?? f(new H($1.n + "x"), "sf2x")), new It("sf"), ($2 ?? $1).n != ""; }
sub sx_msel_list() { list r = map ($2 ?? f($1, "sr2")), hl("sr"), ($2 ?? $1).n != ""; }
sub sx_sel_print() { list r = select new PIt("ta", 4), ($2 ?? pf($1, "ta3")).n != ""; }
sub sx_msel_print() { list r = map ($2 ?? pf($1, "tb3")), new PIt("tb", 4), ($2 ?? $1).n != ""; }
sub sx_sel_h() {
    try {
        list r = select new It("ua", 4), ($2 ?? f($1, "ua3")).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_msel_body_h() {
    try {
        list r = map ($2 ?? f($1, "ub3")), new It("ub", 4), b($1, "none");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_msel_pred_h() {
    try {
        list r = map $1, new It("uc", 4), ($2 ?? f($1, "uc3")).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_msel_print_h() {
    try {
        list r = map ($2 ?? pf($1, "ud3")), new PIt("ud", 4), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# nested operators
sub sx_sel_nested() {
    list r = select new LIt("sg", 2), (select new LIt("sh" + $1.n, 3), ($2 ?? f($1, "shsg22")).n != "").size() > 0;
}
sub sx_msel_nested() {
    list r = map (map ($2 ?? f($1, "sjsi22")), new LIt("sj" + $1.n, 3), ($2 ?? $1).n != ""), new LIt("si", 2),
        ($2 ?? $1).n != "";
}
sub sx_sel_in_map() {
    list r = map (select new LIt("sl" + $1.n, 3), ($2 ?? f($1, "slsk22")).n != ""), new LIt("sk", 2);
}
sub sx_msel_in_sel() {
    list r = select new LIt("ve", 2), (map ($2 ?? f($1, "vfve22")), new LIt("vf" + $1.n, 3), ($2 ?? $1).n != "").size();
}
sub sx_nested_h() {
    try {
        list r = map (select new LIt("vh" + $1.n, 3), ($2 ?? f($1, "vhvg22")).n != ""), new LIt("vg", 2);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# two or more operators in a function without a fold, whose exits release the iterators last created first
# (qore#8006)
sub sx_two_maps() { list r = map (map f($1, "snsm22"), new LIt("sn" + $1.n, 2)), new LIt("sm", 2); }
sub sx_map_sel() { list r = map (select new LIt("sp" + $1.n, 2), b($1, "spso22")), new LIt("so", 2); }
sub sx_three() {
    list r = map (map (select new LIt("wc" + $1.n, 2), b($1, "wcwbwa121")), new LIt("wb" + $1.n, 2)),
        new LIt("wa", 2);
}
sub sx_two_maps_list() { list r = map (map f($1, "wd2"), new LIt("wd", 3)), hl("we"); }
sub sx_two_maps_bi() {
    list r = map (map (1 / ($1.n == "wgwf22" ? 0 : 1)), new LIt("wg" + $1.n, 2)), new LIt("wf", 2);
}
#! an iterator whose next() raises after its first element when its prefix is \a r
class XNIt inherits LIt {
    public {
        string r;
    }
    constructor(string pp, string rr) : LIt(pp, 2) {
        r = rr;
    }
    bool next() {
        if (i == 1 && p == r) {
            throw "NEXT";
        }
        return It::next();
    }
}
sub sx_next3() {
    list r = map (map (map $1.n, new XNIt("xa" + $1.n, "xaxbxc12")), new LIt("xb" + $1.n, 2)), new LIt("xc", 2);
}
sub sx_next_sel() {
    list r = map (map (select new XNIt("xd" + $1.n, "xdxexf12"), $1.n != ""), new LIt("xe" + $1.n, 2)),
        new LIt("xf", 2);
}
sub sx_msel_pred_only() { list r = map f($1, "ya3"), new It("ya", 4), ($2 ?? $1).n != ""; }
sub sx_msel_tlist_h() {
    try {
        list r = map ($2 ?? f($1, "yb2")), hl("yb"), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_hmsel() { hash r = map {$1.n: f($1, "yc3")}, new It("yc", 4), ($2 ?? $1).n != ""; }
sub sx_hmsel2() { hash r = map {$1.n: ($2 ?? f($1, "yd3"))}, new It("yd", 4), ($2 ?? $1).n != ""; }
sub sx_hmsel_h() {
    try {
        hash r = map {$1.n: ($2 ?? f($1, "ye3"))}, new It("ye", 4), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_hmsel_tlist() { hash r = map {$1.n: ($2 ?? f($1, "yf2"))}, hl("yf"), ($2 ?? $1).n != ""; }
sub sx_hmsel_tlist_h() {
    try {
        hash r = map {$1.n: ($2 ?? f($1, "yg2"))}, hl("yg"), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_msel_recv() { list r = map ($2 ?? $1).raise("yh3"), new It("yh", 4), ($2 ?? $1).n != ""; }
sub sx_msel_pred_raise() { list r = map ($2 ?? $1), new It("yi", 4), ($2 ?? $1).raise("yi3") != ""; }
sub sx_msel_lit() { list r = map ($2 ?? f($1, "yj3")), new LIt("yj", 4), ($2 ?? $1).n != ""; }

#! an object whose constructor raises when its name is \a r
class XC {
    constructor(string n, string r) {
        if (n == r) {
            throw "CTOR";
        }
    }
}
sub sx_ctor() { list r = map (map new XC($1.n, "zbza12"), new LIt("zb" + $1.n, 2)), new LIt("za", 2); }
sub sx_ctor3() {
    list r = map (map (map new XC($1.n, "zezdzc121"), new LIt("ze" + $1.n, 2)), new LIt("zd" + $1.n, 2)),
        new LIt("zc", 2);
}
sub sx_ctor_sel() {
    list r = map (select new LIt("zg" + $1.n, 2), exists new XC($1.n, "zgzf12")), new LIt("zf", 2);
}
sub sx_bi() {
    list r = map (map ($1.n == "zizh12" ? 1 / ($1.n.size() - $1.n.size()) : 1), new LIt("zi" + $1.n, 2)),
        new LIt("zh", 2);
}
#! an iterator whose elements are iterators (LIt, or IIt with depth > 1), whose releases are logged
class IIt inherits LIt {
    public {
        int depth;
    }
    constructor(string pp, int d) : LIt(pp, 2) {
        depth = d;
    }
    auto getValue() {
        return depth > 1 ? new IIt(p + i, depth - 1) : new LIt(p + i, 2);
    }
}
sub sx_iters() { list r = map (map (map f($1, "ua112"), $1), $1), new IIt("ua", 2); }
sub sx_iters_bi() {
    list r = map (map (map ($1.n == "ub112" ? 1 / ($1.n.size() - $1.n.size()) : 1), $1), $1), new IIt("ub", 2);
}
sub sx_iters_sel() { list r = map (select (map $1, $1), b($1, "uc112")), new IIt("uc", 2); }
# a borrowed Phi in a select and a map with a handler, in a fold's expression, a chain of Phis and a ?: operator
# (qore#8006)
sub sx_v_sel_h() {
    try {
        list r = select new It("va", 4), ($2 ?? $1).raise("va3") != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_v_sel_n_h() {
    try {
        list r = select new It("vb", 4), ($2 ?? $1).n != "" && b($1, "vb3");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_v_map_h() {
    try {
        list r = map ($2 ?? $1).raise("vc3"), new It("vc", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_v_map_n_h() {
    try {
        list r = map ($2 ?? $1).n + f($1, "vd3").n, new It("vd", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_v_fold() { auto r = foldl ($3 ?? $2).n + f($2, "ve3").n, new It("ve", 4); }
sub sx_v_chain() { list r = map ($2 ?? f($1, "vg3")), new It("vg", 4), (($2 ?? $1) ?? $1).n != ""; }
sub sx_v_ternary() { list r = map ($2 ?? f($1, "vh3")), new It("vh", 4), ($2 ? $2 : $1).n != ""; }
sub sx_v_ternary_h() {
    try {
        list r = map ($2 ?? f($1, "vi3")), new It("vi", 4), ($2 ? $2 : $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub sx_v_foreach() { foreach H h in (new It("vj", 4)) { auto x = ($2 ?? h).n + f(h, "vj3").n; } }
# a select or map-select that is a stage of a fused pipeline (a map stage before it), whose predicate reads the
# stage's input through a Phi (($2 ?? $1), ($2 ? $2 : $1), ($2 ?* $1)), with a handler in the function, and whose map
# expression or a later stage raises: the stage's input is released before the pipeline's iterator, as the AST
# interpreter's functional iterators hold no reference of their own to the Phi's value (qore#8095)
sub fs_msel() {
    try {
        list r = map f($1, "fsa2x"), (map m($1, "none"), new LIt("fsa")), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_me() {
    try {
        list r = map f($1, "fsb2x"), (map m($1, "none"), new LIt("fsb")), ($2 ?? $1).me();
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_phi() {
    try {
        list r = map f($1, "fsc2x"), (map m($1, "none"), new LIt("fsc")), ($2 ?? $1);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_ternary() {
    try {
        list r = map f($1, "fsd2x"), (map m($1, "none"), new LIt("fsd")), ($2 ? $2 : $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_vcoalesce() {
    try {
        list r = map f($1, "fse2x"), (map m($1, "none"), new LIt("fse")), ($2 ?* $1).me();
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_chain() {
    try {
        list r = map f($1, "fsf2x"), (map m($1, "none"), new LIt("fsf")), (($2 ?? $1) ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_two_maps() {
    try {
        list r = map f($1, "fsg2xx"), (map m($1, "none"), (map m($1, "none"), new LIt("fsg"))), ($2 ?? $1).me();
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_list() {
    try {
        list r = map f($1, "fsh2x"), (map m($1, "none"), hl("fsh")), ($2 ?? $1).n != "";
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_later() {
    try {
        list r = map f($1, "fsi1xx"), (map m($1, "none"), (map m($1, "none"), new LIt("fsi")), ($2 ?? $1).me());
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_msel_later_stage() {
    try {
        list r = map $1, (map m($1, "fsj1xx"), (map m($1, "none"), (map m($1, "none"), new LIt("fsj")),
            ($2 ?? $1).n != ""));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel() {
    try {
        list r = map f($1, "fsk2x"), (select (map m($1, "none"), new LIt("fsk")), ($2 ?? $1).n != "");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel_ternary() {
    try {
        list r = map f($1, "fsl2x"), (select (map m($1, "none"), new LIt("fsl")), ($2 ? $2 : $1).me());
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel_stage() {
    try {
        list r = map $1, (map m($1, "fsm1x"), (select (map m($1, "none"), new LIt("fsm")), ($2 ?* $1).n != ""));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel_two_maps() {
    try {
        list r = map f($1, "fsn2xx"), (select (map m($1, "none"), (map m($1, "none"), new LIt("fsn"))),
            ($2 ?? $1).n != "");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel_list() {
    try {
        list r = map f($1, "fso2x"), (select (map m($1, "none"), hl("fso")), ($2 ?? $1).n != "");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_sel_fold() {
    try {
        auto r = foldl g($1.n, $2.n, "fst2x"), (select (map m($1, "none"), new LIt("fst")), ($2 ?? $1).n != "");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_takewhile() {
    try {
        list r = map f($1, "fss2x"), (takewhile ($2 ?? $1).n != "", (map m($1, "none"), new LIt("fss")));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_foreach_msel() {
    try {
        foreach H h in (map f($1, "fsp2"), new LIt("fsp"), ($2 ?? $1).me()) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_foreach_sel() {
    try {
        foreach H h in (map f($1, "fsq2"), (select new LIt("fsq"), ($2 ?? $1).n != "")) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fs_foreach_sel_body() {
    try {
        foreach H h in (select new LIt("fsr"), ($2 ? $2 : $1).n != "") {
            f(h, "fsr2");
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# a foreach statement over a fused pipeline, with a handler in the function, whose later stage raises after a map
# stage: the value of the map stage, the input of the stage that raised, is released before the pipeline's iterator,
# as the functional iterator of the stage that raised holds it in the AST interpreter (qore#8096).  The stages that
# raise call a function with a value that a method of their input gave ($1.raise("none")), which the compiled modes
# lower in a temp scope of their own, so that the raise released the input only with the statement's temporaries
bool sub bs(string s, string name) { if (s == name) { throw "BODY"; } return True; }
H sub hs(string s, string name) { if (s == name) { throw "BODY"; } return new H(s + "y"); }
sub ff_two_maps() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffa2x"), (map m($1, "none"), new LIt("ffa"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_new() {
    try {
        foreach bool v in (map bs($1.raise("none"), "ffb2x"), (map new H($1.n + "x"), new LIt("ffb"))) {
            log += "body " + v;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_three_maps() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffc2xx"), (map m($1, "none"), (map m($1, "none"),
                new LIt("ffc")))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_three_maps_mid() {
    try {
        foreach H h in (map m($1, "none"), (map hs($1.raise("none"), "ffd2x"), (map m($1, "none"),
                new LIt("ffd")))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_list() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffe2x"), (map m($1, "none"), hl("ffe"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_map_sel() {
    try {
        foreach H h in (select (map m($1, "none"), new LIt("fff")), bs($1.raise("none"), "fff2x")) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_map_msel() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffg2x"), (map m($1, "none"), new LIt("ffg")), $1.n != "") {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_map_msel_pred() {
    try {
        foreach H h in (map m($1, "none"), (map m($1, "none"), new LIt("ffh")), bs($1.raise("none"), "ffh2x")) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_map_msel_obj() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffi2x"), (map m($1, "none"), new LIt("ffi")), $1.me()) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_take() {
    try {
        foreach H h in (take 5, (map hs($1.raise("none"), "ffk2x"), (map m($1, "none"), new LIt("ffk")))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# the value of the map stage is a Phi: of two new objects, of a new object and an implicit argument, and of the
# stage's input and an implicit argument
sub ff_stage_ternary() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffs2x"), (map ($1.n =~ /1/ ? m($1, "none") : new H($1.n + "x")),
                new LIt("ffs"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_stage_coalesce() {
    try {
        foreach H h in (map hs($1.raise("none"), "fft2x"), (map ($2 ?? m($1, "none")), new LIt("fft"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_stage_input() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffu1"), (map ($2 ?? $1), new LIt("ffu"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# a stage that calls the raising function with its input, and a raise in the loop's body: the order of the AST
# interpreter already, which must stay so
sub ff_direct() {
    try {
        foreach H h in (map m($1, "ffr2x"), (map m($1, "none"), new LIt("ffr"))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_body() {
    try {
        foreach H h in (map m($1, "none"), (map m($1, "none"), new LIt("ffj"))) {
            f(h, "ffj2xx");
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# the input of the stage that raised is the value of a map stage, and a select, map-select or takewhile stage before
# it read its input through a Phi: the Phi's value, which the AST interpreter released when the map stage took it, is
# released first (qore#8095, which this makes observable in a foreach statement)
sub ff_phi_sel() {
    try {
        foreach H h in (map m($1, "ffl1x"), (map m($1, "none"), (select new LIt("ffl"), ($2 ?? $1).n != ""))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_phi_msel() {
    try {
        foreach H h in (map m($1, "ffm1xx"), (map m($1, "none"), (map m($1, "none"), new LIt("ffm")),
                ($2 ?? $1).me())) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_phi_takewhile() {
    try {
        foreach H h in (map m($1, "ffn1x"), (map m($1, "none"), (takewhile ($2 ?* $1).n != "", new LIt("ffn")))) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub ff_phi_msel_map() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffo1x"), (map m($1, "none"), new LIt("ffo")), ($2 ?? $1).n != "") {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# handler-less fused foreach (no saved exception target): frame-exit order must match AST (Refs #8096)
sub ff_no_handler() {
    foreach H h in (map hs($1.raise("none"), "ffp2x"), (map m($1, "none"), new LIt("ffp"))) {
        log += "body " + h.n;
    }
}
# owning predicate-Phi chain (($2 ?? $1.me()) ?? $1) over a map stage's value in a fused foreach with a normal
# iteration before the raise: exercises exception-only cleanup releases in IR/JIT/tiered/AOT (Refs #8096)
sub ff_phi_sel_takeover() {
    try {
        foreach H h in (map hs($1.raise("none"), "ffq2x"),
                (select (map m($1, "none"), new LIt("ffq")), (($2 ?? $1.me()) ?? $1).n != "")) {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
#! a logged iterator whose next() raises after yielding the first element (Refs #8096)
class LNextIt inherits LIt {
    constructor(string pp) : LIt(pp, 3) {
    }

    bool next() {
        if (i == 1) {
            throw "NEXT";
        }
        return LIt::next();
    }
}
# map stage whose value is an element-derived Phi ($2 ?? $1), read by a later select, followed by next() raising
sub ff_stage_phi_sel_next() {
    try {
        foreach H h in (select (map ($2 ?? $1), new LNextIt("ffv")), $1.n != "none") {
            log += "body " + h.n;
        }
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# folds whose expression gives the accumulator and the element through Phis (($3 ?? $1).n, ($3 ?? $2).n) and
# raises, with and without a handler: the accumulator is released before the element (qore#8050)
sub fx_it() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "ka3"), new It("ka", 4); }
sub fx_elem() { auto r = foldl g($1.n, ($3 ?? $2).n, "kb3"), new It("kb", 4); }
sub fx_first() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "kc2"), new It("kc", 4); }
sub fx_chain() { auto r = foldl g((($3 ?? $1) ?? $2).n, (($3 ?? $2) ?? $1).n, "kd3"), new It("kd", 4); }
sub fx_list() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "ke3"), ahl("ke"); }
sub fx_tlist() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "kf3"), hl("kf"); }
sub fx_lit() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "kg3"), new LIt("kg", 4); }
sub fx_nested() {
    auto r = foldl g(($3 ?? $1).n, (foldl g(($3 ?? $1).n, ($3 ?? $2).n, "kh3"), new LIt("kh", 4)).n, "none"),
        new LIt("ki", 3);
}
sub fx_inner_call() { auto r = foldl g(($3 ?? $1).n, g("x", "kj", "kj").n, "none"), new LIt("kj", 3); }
sub fx_ctx() { auto r = foldl ($3 ?? g($1.n, "kk2", "kk2")), new LIt("kk", 3); }
sub fx_sel() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "kl3"), (select new It("kl", 4), b($1, "none")); }
sub fx_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "la3"), new It("la", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_first_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "lb2"), new It("lb", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_list_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "lc3"), ahl("lc");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_chain_h() {
    try {
        auto r = foldl g((($3 ?? $1) ?? $2).n, (($3 ?? $2) ?? $1).n, "ld3"), new It("ld", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_nested_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, (foldl g(($3 ?? $1).n, ($3 ?? $2).n, "le3"), new LIt("le", 4)).n, "none"),
            new LIt("lf", 3);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# with a handler, the element whose last use is the fold's implicit argument list, which then holds it alone
sub fx_inner_call_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, g("x", "lg", "lg").n, "none"), new LIt("lg", 3);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_ctx_h() {
    try {
        auto r = foldl ($3 ?? g($1.n, "lh2", "lh2")), new LIt("lh", 3);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_foldr_h() {
    try {
        auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "li1"), ahl("li");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fx_sel_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "lj3"), (select new It("lj", 4), b($1, "none"));
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# Phis that can give either value, the first of them holding the element
H sub ge(string e, string a, string name) { if (e == name) { throw "BODY"; } return new H(a + "+" + e); }
sub fx_either() { auto r = foldl ge((($3 ?? $2) ?? $1).n, (($3 ?? $1) ?? $2).n, "lk2"), new It("lk", 4); }
sub fx_either_h() {
    try {
        auto r = foldl ge((($3 ?? $2) ?? $1).n, (($3 ?? $1) ?? $2).n, "ll2"), new It("ll", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# a foldr with no handler in the function whose expression gives its accumulator and its element through Phis and
# raises: its exit lists release them as a foldl's do, before the list's elements (qore#8076)
sub rx_list() { auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "ja1"), ahl("ja"); }
sub rx_tlist() { auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "jb1"), hl("jb"); }
sub rx_elem() { auto r = foldr g($1.n, ($3 ?? $2).n, "jc1"), ahl("jc"); }
sub rx_acc() { auto r = foldr g(($3 ?? $1).n, $2.n, "jd1"), ahl("jd"); }
sub rx_first() { auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "je2"), ahl("je"); }
sub rx_chain() { auto r = foldr g((($3 ?? $1) ?? $2).n, (($3 ?? $2) ?? $1).n, "jf1"), ahl("jf"); }
sub rx_either() { auto r = foldr ge((($3 ?? $2) ?? $1).n, (($3 ?? $1) ?? $2).n, "jg2"), ahl("jg"); }
sub rx_sel() { auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "jh1"), (select ahl("jh"), b($1, "none")); }
# the temporaries of a foldr's expression, released before its accumulator and element (qore#7976, qore#8076)
sub rx_call_temps() { auto r = foldr g(new H("a" + $2.n).n, new H("b" + $2.n).raise("bji2"), "none"), ahl("ji"); }
sub rx_inner_src() { auto r = foldr g($1.n, (foldl g($1.n, $2.n, "jj2"), new LIt("jj")).n, "none"), ahl("jk"); }
sub rx_nested() {
    auto r = foldr g(($3 ?? $1).n, (foldr g(($3 ?? $1).n, ($3 ?? $2).n, "jl1"), ahl("jl")).n, "none"), ahl("jm");
}
# folds whose expression gives the accumulator or the element through Phis (($3 ?? $1).n), on the normal path: the
# accumulator and then the element are released when the expression has given the next accumulator (qore#8075)
sub fn_it() { auto r = foldl g(($3 ?? $1).n, $2.n, "none"), new It("ma"); log += "result " + r.n; }
sub fn_both() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "none"), new It("mb"); log += "result " + r.n; }
sub fn_chain() { auto r = foldl g((($3 ?? $1) ?? $2).n, $2.n, "none"), new It("mc"); log += "result " + r.n; }
sub fn_either() {
    auto r = foldl ge((($3 ?? $2) ?? $1).n, (($3 ?? $1) ?? $2).n, "none"), new It("md");
    log += "result " + r.n;
}
sub fn_first() { auto r = foldl g(($3 ?? $1).n, $2.n, "none"), new It("me", 2); log += "result " + r.n; }
sub fn_list() { auto r = foldl g(($3 ?? $1).n, $2.n, "none"), ahl("mf"); log += "result " + r.n; }
sub fn_list_both() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "none"), ahl("mx"); log += "result " + r.n; }
sub fn_tlist() { auto r = foldl g(($3 ?? $1).n, $2.n, "none"), hl("mg"); log += "result " + r.n; }
sub fn_lit() { auto r = foldl g(($3 ?? $1).n, $2.n, "none"), new LIt("mh", 3); log += "result " + r.n; }
sub fn_inner() {
    auto r = foldl g(($3 ?? $1).n, (foldl g(($3 ?? $1).n, $2.n, "none"), new LIt("mi")).n, "none"),
        new LIt("mj");
    log += "result " + r.n;
}
sub fn_sel() {
    auto r = foldl g(($3 ?? $1).n, $2.n, "none"), (select new It("mk"), b($1, "none"));
    log += "result " + r.n;
}
sub fn_pf() {
    auto r = foldl g(($3 ?? $1).n, $2.n, "none"), (map new H($1.n + "x"), new It("ml"));
    log += "result " + r.n;
}
sub fn_pf_elem() {
    auto r = foldl g($1.n, ($3 ?? $2).n, "none"), (map new H($1.n + "x"), new It("mm"));
    log += "result " + r.n;
}
sub fn_pf_sel() {
    auto r = foldl g(($3 ?? $1).n, $2.n, "none"), (select (map new H($1.n + "x"), new It("mn")), b($1, "none"));
    log += "result " + r.n;
}
sub fn_foldr() { auto r = foldr g(($3 ?? $1).n, $2.n, "none"), ahl("mo"); log += "result " + r.n; }
sub fn_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, $2.n, "none"), new It("mp");
        log += "result " + r.n;
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fn_raise() { auto r = foldl g(($3 ?? $1).n, $2.n, "mq3"), new It("mq", 4); }
sub fn_raise_h() {
    try {
        auto r = foldl g(($3 ?? $1).n, $2.n, "mr3"), new It("mr", 4);
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fn_empty() { auto r = foldl g(($3 ?* $1).n, $2.n, "none"), new It("ms"); log += "result " + r.n; }
sub fn_ternary() { auto r = foldl g(($3 ? $3 : $1).n, $2.n, "none"), new It("mt"); log += "result " + r.n; }
# the next accumulator is a Phi
sub fn_result() { auto r = foldl ($3 ?? $1), new It("mu"); log += "result " + r.n; }
sub fn_result_elem() { auto r = foldl ($3 ?? $2), new It("mv"); log += "result " + r.n; }
sub fn_result_chain() { auto r = foldl (($3 ?? $2) ?? $1), new It("mw"); log += "result " + r.n; }
# foldr whose expression reads the element through a Phi, and the elements of an iterator that logs their creation:
# each element is released before the next one is taken, also by native code, whose Phi of the element takes the
# element's slot over (qore#8089)
sub fn_foldr_both() { auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "none"), ahl("my"); log += "result " + r.n; }
sub fn_foldr_elem() { auto r = foldr g($1.n, ($3 ?? $2).n, "none"), ahl("mz"); log += "result " + r.n; }
#! an iterator that logs the creation of each element
class NIt inherits It {
    constructor(string pp, int m = 3) : It(pp, m) {
    }

    auto getValue() {
        log += "new " + p + i;
        return new H(p + i);
    }
}
sub fn_elem_new() { auto r = foldl g($1.n, ($3 ?? $2).n, "none"), new NIt("na"); log += "result " + r.n; }
sub fn_both_new() { auto r = foldl g(($3 ?? $1).n, ($3 ?? $2).n, "none"), new NIt("nb"); log += "result " + r.n; }
# Phis that always give one value, which the optimizer replaces with it: the accumulator or the element is not
# released before the next element
sub fn_foldr_h() {
    try {
        auto r = foldr g(($3 ?? $1).n, $2.n, "none"), ahl("of");
        log += "result " + r.n;
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fn_foldr_both_h() {
    try {
        auto r = foldr g(($3 ?? $1).n, ($3 ?? $2).n, "none"), ahl("og");
        log += "result " + r.n;
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
sub fn_same() { auto r = foldl g(($1 ?? $1).n, $2.n, "none"), new It("oa"); log += "result " + r.n; }
sub fn_same_cond() { auto r = foldl g(($2 ? $1 : $1).n, $2.n, "none"), new It("ob"); log += "result " + r.n; }
sub fn_same_elem() { auto r = foldl g(($2 ?? $2).n, $1.n, "none"), new It("oc"); log += "result " + r.n; }
sub fn_same_foldr() { auto r = foldr g(($1 ?? $1).n, $2.n, "none"), ahl("od"); log += "result " + r.n; }
sub fn_same_pf() {
    auto r = foldl g(($1 ?? $1).n, $2.n, "none"), (map new H($1.n + "x"), new It("oe"));
    log += "result " + r.n;
}
# a map-select, a select and a hash map-select over an iterator whose predicate is a Phi that can only give the
# element: the redundant Phi elimination replaces it with the element, and the last element is released before the
# iterator, when its next() ends, also by native code (qore#8242)
sub tp_msel() { list r = map $1.n, new LIt("ta", 3), ($1.n == "x" ? $1 : $1); log += "result " + r.join(","); }
sub tp_msel_coal() { list r = map $1.n, new LIt("tc", 3), ($1 ?? $1); log += "result " + r.join(","); }
sub tp_sel() {
    list r = select new LIt("te", 3), ($1.n == "x" ? $1 : $1);
    log += "result " + (map $1.n, r).join(",");
}
sub tp_hmsel() {
    hash r = map {$1.n: True}, new LIt("tf", 3), ($1.n == "x" ? $1 : $1);
    log += "result " + r.keys().join(",");
}
sub tp_msel_h() {
    try {
        list r = map $1.n, new LIt("tg", 3), ($1.n == "x" ? $1 : $1);
        log += "result " + r.join(",");
    } catch (hash<ExceptionInfo> ex) {
        log += "inner catch";
    }
}
# a raise in the fold's own frame, which the debugger dismisses
sub foldl_dismiss() {
    int zero = 0;
    auto r = foldl ($2.n == "at2" ? (1 / zero) : $2), new It("at");
    log += "after";
}

const Cases = (
    "foldl_it", "foldl_it_ctx", "foldl_list", "foldl_tlist", "foldl_acc", "foldl_acc_list", "foldl_acc_tlist",
    "foldl_first", "foldr_list", "foldr_acc", "map_it", "map_it_ctx", "map_list", "map_new", "select_it",
    "map_select_it", "hmap_it", "take_it", "foreach_it", "foldl_it_handler", "foldl_acc_handler", "foldl_it_normal",
    "foldl_args", "foldl_nested", "foldl_nested_outer", "foldl_loop", "foldl_break", "foldl_after", "foldl_rethrow",
    "foldl_handler_after", "foldl_dtor", "foldl_acc_ctx", "foldl_next", "foldl_inner_src", "foldl_recv",
    "foldl_recv_method", "foldl_recv_inner", "foldl_call_temps", "foldl_nested3", "foldl_inner_loop",
    "foldl_inner_handler", "foldl_recv_handler", "foldl_map_recv", "foldl_inner_normal", "foldl_map_part",
    "foldl_select_part", "foldl_map_part_nested", "foldl_map_list", "foldl_select_list", "foldl_map_new",
    "foldl_dtor_raises", "foldl_acc_dtor_raises", "foldl_in_foreach", "foldl_ret", "foldl_arg", "foldl_in_maps",
    "foldl_in_three", "foldl_in_maps_iters", "foldl_in_maps_lists", "foldl_in_maps3", "foldl_in_maps_new",
    "foldl_in_maps_handler", "foldl_weak", "foldl_locals", "foldl_before_first", "foldl_on_error", "foldl_on_exit",
    "pf_map", "pf_map3", "pf_stage", "pf_stage2", "pf_sel", "pf_sel_fold", "pf_first", "pf_first3", "pf_coalesce",
    "pf_args", "pf_args_stage", "pf_two_maps", "pf_two_maps_inner", "pf_two_maps_outer", "pf_three_maps", "pf_sel_map",
    "pf_sel_map_stage", "pf_map_sel", "pf_map_sel_stage", "pf_map_sel_map", "pf_sel_skip", "pf_two_sels",
    "pf_takewhile", "pf_takewhile_map", "pf_map_select", "pf_map_select_fold", "pf_take", "pf_sel_loop", "pf_sel_temp",
    "pf_sel_temp_handler", "pf_sel_nested", "pf_sel_dismiss", "pf_sel_map_dismiss", "pf_sel_fold_dismiss",
    "pf_map_fold_dismiss", "pf_local", "pf_local_assigned", "pf_nested", "pf_nested_outer", "pf_in_map",
    "pf_map_handler", "pf_stage_handler", "pf_sel_handler", "pf_first_handler", "pf_two_maps_handler", "pf_normal",
    "pf_normal_first", "pf_normal_add", "pf_normal_two_maps", "pf_normal_sel_map", "pf_normal_local", "pf_normal_sel",
    "sx_sel", "sx_sel_list", "sx_sel_lit", "sx_msel_body", "sx_msel_pred", "sx_msel_both", "sx_msel_new",
    "sx_msel_list", "sx_sel_print", "sx_msel_print", "sx_sel_h", "sx_msel_body_h", "sx_msel_pred_h", "sx_msel_print_h",
    "sx_sel_nested", "sx_msel_nested", "sx_sel_in_map", "sx_msel_in_sel", "sx_nested_h", "sx_two_maps", "sx_map_sel",
    "sx_three", "sx_two_maps_list", "sx_two_maps_bi", "sx_next3", "sx_next_sel", "sx_msel_pred_only", "sx_msel_tlist_h",
    "sx_hmsel", "sx_hmsel2", "sx_hmsel_h", "sx_hmsel_tlist", "sx_hmsel_tlist_h", "sx_msel_recv", "sx_msel_pred_raise",
    "sx_msel_lit", "sx_ctor", "sx_ctor3", "sx_ctor_sel", "sx_bi", "sx_iters", "sx_iters_bi", "sx_iters_sel",
    "sx_v_sel_h", "sx_v_sel_n_h", "sx_v_map_h", "sx_v_map_n_h", "sx_v_fold", "sx_v_chain", "sx_v_ternary",
    "sx_v_ternary_h", "sx_v_foreach",
    "fs_msel", "fs_msel_me", "fs_msel_phi", "fs_msel_ternary", "fs_msel_vcoalesce", "fs_msel_chain", "fs_msel_two_maps",
    "fs_msel_list", "fs_msel_later", "fs_msel_later_stage", "fs_sel", "fs_sel_ternary", "fs_sel_stage",
    "fs_sel_two_maps", "fs_sel_list", "fs_sel_fold", "fs_takewhile", "fs_foreach_msel", "fs_foreach_sel",
    "fs_foreach_sel_body",
    "ff_two_maps", "ff_new", "ff_three_maps", "ff_three_maps_mid", "ff_list", "ff_map_sel", "ff_map_msel",
    "ff_map_msel_pred", "ff_map_msel_obj", "ff_take", "ff_stage_ternary", "ff_stage_coalesce", "ff_stage_input",
    "ff_direct", "ff_body", "ff_phi_sel", "ff_phi_msel", "ff_phi_takewhile", "ff_phi_msel_map",
    "ff_no_handler", "ff_phi_sel_takeover", "ff_stage_phi_sel_next",
    "fx_it", "fx_elem", "fx_first", "fx_chain", "fx_list", "fx_tlist", "fx_lit", "fx_nested", "fx_inner_call", "fx_ctx",
    "fx_sel", "fx_h", "fx_first_h", "fx_list_h", "fx_chain_h", "fx_nested_h", "fx_inner_call_h", "fx_ctx_h",
    "fx_foldr_h", "fx_sel_h", "fx_either", "fx_either_h",
    "rx_list", "rx_tlist", "rx_elem", "rx_acc", "rx_first", "rx_chain", "rx_either", "rx_sel", "rx_call_temps",
    "rx_inner_src", "rx_nested",
    "fn_it", "fn_both", "fn_chain", "fn_either", "fn_first", "fn_list", "fn_list_both",
    "fn_tlist", "fn_lit", "fn_inner", "fn_sel",
    "fn_pf", "fn_pf_elem", "fn_pf_sel", "fn_foldr", "fn_h", "fn_raise", "fn_raise_h", "fn_empty", "fn_ternary",
    "fn_result", "fn_result_elem", "fn_result_chain", "fn_foldr_both", "fn_foldr_elem", "fn_elem_new",
    "fn_both_new",
    "fn_same", "fn_same_cond", "fn_same_elem", "fn_same_foldr", "fn_same_pf",
    "fn_foldr_h", "fn_foldr_both_h",
    "tp_msel", "tp_msel_coal", "tp_sel", "tp_hmsel", "tp_msel_h",
    "foldl_dismiss",
);

#! a debugger that lets the program run: while it is attached, the functions of an AOT executable run their debug IR
class RunDebugger inherits DebugProgram {
    onAttach(ProgramControl pgm, reference rs, reference rts) { rs = DebugRun; }
    onDetach(ProgramControl pgm, reference rs, reference rts) { rs = DebugDetach; }
    onStep(ProgramControl pgm, int blk, *int sid, *int bid, reference flow, reference rs, reference rts) {
        rs = DebugRun;
    }
    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) { rs = DebugRun; }
    onFunctionExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {}
    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
        if (ex.err == "DIVISION-BY-ZERO") {
            dismiss = True;
        }
    }
    onExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {}
}

sub main() {
    # every case runs more than once, so that the functions are compiled with tiered execution
    for (int i = 0; i < 3; ++i) {
        foreach string c in (Cases) {
            log = ();
            try {
                call_function(c);
            } catch (hash<ExceptionInfo> ex) {
                # the exceptions that destructors raised while it left are chained to it
                list<string> errs = (ex.err,);
                for (*hash<ExceptionInfo> e = ex.next; e; e = e.next) {
                    errs += e.err;
                }
                log += "catch " + errs.join(", ");
            }
            printf("%s: %s\n", c, log.join("; "));
        }
    }
}

if (ARGV[0] == "debug") {
    RunDebugger dbg();
    ProgramControl pc = ProgramControl::getProgram();
    dbg.addProgram(pc);
    on_exit dbg.removeProgram(pc);
    main();
} else {
    main();
}
