%modern
%allow-debugger
%allow-weak-references
# operators whose body raises an exception, with and without a handler in the function: the order in which their
# accumulators, elements and sources are released must be that of the AST interpreter; see fold-release-order.qtest
# (qore#7930, qore#7976, qore#7974).  With the argument "debug", the cases run with a debugger attached, so that the
# functions of an AOT executable run their debug IR, the frames hold the values of their returns, and the debugger
# dismisses the DIVISION-BY-ZERO of foldl_dismiss (the statement is left, and the function goes on after it)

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
