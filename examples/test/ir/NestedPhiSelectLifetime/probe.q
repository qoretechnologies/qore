#!/usr/bin/env qore
%modern

class H {
    public {
        string n;
    }
    constructor(string nn) {
        n = nn;
    }
    destructor() {
        printf("rel %s\n", n);
    }
}

class LIt inherits AbstractIterator {
    public {
        string p;
        int limit;
        int i = 0;
    }
    constructor(string pp, int lim) {
        p = pp;
        limit = lim;
    }
    destructor() {
        printf("rel iterator %s\n", p);
    }
    bool next() {
        ++i;
        return i <= limit;
    }
    auto getValue() {
        return new H(p + i);
    }
    bool valid() {
        return i > 0 && i <= limit;
    }
}

H sub m(H h, string mode) {
    return new H(h.n + "x");
}

H sub m_throw(H h, string boom) {
    if (h.n == boom) {
        throw "MAP-ERR", h.n;
    }
    return new H(h.n + "x");
}

bool sub pred_throw(H h, string boom) {
    if (h.n == boom) {
        throw "PRED-ERR", h.n;
    }
    return h.n != "";
}

string sub consume_obj(H h) {
    return h.n;
}

sub np_nested() {
    print("== np_nested ==\n");
    list r = map m($1, "none"), (select new LIt("npp", 3), ($2 ?? ($2 ?? $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_ternary(bool f) {
    print("== np_ternary ==\n");
    list r = map m($1, "none"), (select new LIt("ter", 3), (f ? $2 : (f ? $2 : $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_qstar() {
    print("== np_qstar ==\n");
    list r = map m($1, "none"), (select new LIt("qst", 3), ($2 ?* ($2 ?* $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_three_levels() {
    print("== np_three_levels ==\n");
    list r = map m($1, "none"), (select new LIt("tri", 3), ($2 ?? ($2 ?? ($2 ?? $1))).n != "");
    printf("done %d\n", r.size());
}

sub np_left_nested() {
    print("== np_left_nested ==\n");
    list r = map m($1, "none"), (select new LIt("lft", 3), (($2 ?? $1) ?? $2).n != "");
    printf("done %d\n", r.size());
}

sub np_diamond(bool f) {
    print("== np_diamond ==\n");
    list r = map m($1, "none"), (select new LIt("dia", 3), (f ? ($2 ?? $1) : ($2 ?? $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_map_select() {
    print("== np_map_select ==\n");
    list r = map m($1, "none"), new LIt("msl", 3), ($2 ?? ($2 ?? $1)).n != "";
    printf("done %d\n", r.size());
}

sub np_hash_map_select() {
    print("== np_hash_map_select ==\n");
    hash h = map {$1.n: m($1, "none")}, new LIt("hms", 3), ($2 ?? ($2 ?? $1)).n != "";
    printf("done %d\n", h.size());
}

sub np_local_vars() {
    print("== np_local_vars ==\n");
    *H x;
    *H y;
    list r = map m($1, "none"), (select new LIt("loc", 3), (x ?? (y ?? $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_try_catch() {
    print("== np_try_catch ==\n");
    try {
        list r = map m($1, "none"), (select new LIt("try", 3), ($2 ?? ($2 ?? $1)).n != "");
        printf("done %d\n", r.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s\n", ex.err);
    }
}

sub np_try_catch_pred_throw() {
    print("== np_try_catch_pred_throw ==\n");
    try {
        list r = map m($1, "none"), (select new LIt("pth", 3), pred_throw(($2 ?? ($2 ?? $1)), "pth2"));
        printf("done %d\n", r.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s %s\n", ex.err, ex.desc);
    }
}

sub np_try_catch_map_throw() {
    print("== np_try_catch_map_throw ==\n");
    try {
        list r = map m_throw($1, "mth2"), (select new LIt("mth", 3), ($2 ?? ($2 ?? $1)).n != "");
        printf("done %d\n", r.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s %s\n", ex.err, ex.desc);
    }
}

sub np_mixed_temp_and_elem(bool use_tmp, string p) {
    printf("== np_mixed_%s ==\n", p);
    list r = map m($1, "none"), (select new LIt(p, 3), ($2 ?? (use_tmp ? new H("tmp") : $1)).n != "");
    printf("done %d\n", r.size());
}

sub np_call_outer_temp_vs_borrowing(bool use_tmp, string p) {
    printf("== np_call_outer_%s ==\n", p);
    list r = map m($1, "none"), (select new LIt(p, 3), consume_obj(use_tmp ? new H("otmp") : ($2 ?? $1)) != "");
    printf("done %d\n", r.size());
}

sub np_foreach() {
    print("== np_foreach ==\n");
    foreach H o in (map m($1, "none"), (select new LIt("fe", 3), ($2 ?? ($2 ?? $1)).n != "")) {
        printf("body %s\n", o.n);
    }
    print("done fe\n");
}

sub np_foldl_nested() {
    print("== np_foldl_nested ==\n");
    *H r = foldl ($1 ?? ($2 ?? $1)), (select new LIt("fld", 3), ($2 ?? ($2 ?? $1)).n != "");
    printf("done %s\n", r.n);
}

sub np_consumable_chain() {
    print("== np_consumable_chain ==\n");
    string s = consume_obj((new H("c1") ?? new H("c2")) ?? new H("c3"));
    printf("after %s\n", s);
}

np_nested();
np_ternary(False);
np_qstar();
np_three_levels();
np_left_nested();
np_diamond(False);
np_map_select();
np_hash_map_select();
np_local_vars();
np_try_catch();
np_try_catch_pred_throw();
np_try_catch_map_throw();
np_mixed_temp_and_elem(False, "mxf");
np_mixed_temp_and_elem(True, "mxt");
np_call_outer_temp_vs_borrowing(False, "cotf");
np_call_outer_temp_vs_borrowing(True, "cott");
np_foreach();
np_foldl_nested();
np_consumable_chain();
