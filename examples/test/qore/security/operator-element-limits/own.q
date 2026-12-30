# Copyright (C) 2026 Qore Technologies, s.r.o.
# the code of the sandbox of operator-element-limits.qtest (qore#10192)
%modern
%requires TrustedOps
# the argument of a case
auto sub make_arg(string kind, int n) {
    switch (kind) {
        case "ints": { list<int> l = (); for (int i = 1; i <= n; ++i) { l += i; } return l; }
        case "floats": { list<float> l = (); for (int i = 1; i <= n; ++i) { l += i.toFloat(); } return l; }
        case "lists": { list<list<int>> l = (); for (int i = 1; i <= n; ++i) { list<int> e = (i,); push l, e; } return l; }
        case "any": { list<auto> l = (); for (int i = 1; i <= n; ++i) { l += i; } return l; }
        case "hashes": { list<hash<auto>> l = (); for (int i = 1; i <= n; ++i) { l += {"a": i, "k": "k" + i, "x": 1.5}; } return l; }
        case "text": { string t; for (int i = 1; i <= n; ++i) { t += "a"; } return t; }
        case "hash": { hash<auto> h = {}; for (int i = 1; i <= n; ++i) { h{"k" + i} = i; } return h; }
        case "ihashes": { list<hash<string, int>> l = (); for (int i = 1; i <= n; ++i) { hash<string, int> h{"a"} = i; l += h; } return l; }
        case "nopos": { return new NoPosIt(n); }
    }
    return n;
}
class It inherits AbstractIterator {
    private { int n; int i = 0; }
    constructor(int n) { self.n = n; }
    bool next() { if (i >= n) { i = 0; return False; } ++i; return True; }
    int getValue() { return i; }
    bool valid() { return i > 0; }
}
# an iterator without a position: linked nodes with only next()/getValue()/valid()
class NoPosNode {
    public { int v; *NoPosNode nxt; }
    constructor(int v, *NoPosNode nxt) { self.v = v; self.nxt = nxt; }
}
class NoPosIt inherits AbstractIterator {
    private { *NoPosNode head; *NoPosNode cur; bool started = False; }
    constructor(int n) {
        *NoPosNode h;
        for (int k = n; k >= 1; --k) { h = new NoPosNode(k, h); }
        head = h;
    }
    constructor(*NoPosNode h) { head = h; }
    static NoPosIt of2() { return new NoPosIt(new NoPosNode(1, new NoPosNode(2))); }
    static NoPosIt of3() { return new NoPosIt(new NoPosNode(1, new NoPosNode(2, new NoPosNode(3)))); }
    bool next() {
        if (!started) { started = True; cur = head; } else if (cur) { cur = cur.nxt; }
        if (!cur) { started = False; return False; }
        return True;
    }
    int getValue() { return cur.v; }
    bool valid() { return exists cur; }
}
# an unbounded iterator without a position (for thread-cancel and time-limit rows)
class NoPosInfIt inherits AbstractIterator {
    private { bool on = False; int v = 0; }
    bool next() { on = True; v = (v % 7) + 1; return True; }
    int getValue() { return v; }
    bool valid() { return on; }
}
auto sub f_map_list(list<int> l) { auto r = map $1 + 1, l; return r.size(); }
auto sub f_map_any(list<auto> l) { auto r = map $1.toString(), l; return r.size(); }
auto sub f_map_index(list<int> l) { auto r = map $# * $1, l; return r.size(); }
auto sub f_map_range(int n) { auto r = map $1, xrange(0, n); return r.size(); }
auto sub f_map_iter(int n) { auto r = map $1, new It(n); return r.size(); }
auto sub f_map_square(list<int> l) { auto r = map $1 * $1, l; return r.size(); }
auto sub f_map_scale(list<int> l) { auto r = map $1 * 3, l; return r.size(); }
auto sub f_map_scale_f(list<float> l) { auto r = map $1 * 3.0, l; return r.size(); }
auto sub f_map_key(list<hash<auto>> l) { auto r = map $1.a, l; return r.size(); }
auto sub f_map_key_i(list<hash<string, int>> l) { auto r = map $1.a, l; return r.size(); }
auto sub f_map_key_o(list<hash<string, int>> l) { auto r = map $1.a + 2, l; return r.size(); }
auto sub f_map_key_s(list<hash<string, int>> l) { auto r = map $1.a * 2, l; return r.size(); }
auto sub f_map_sel(list<int> l) { auto r = map $1 + 1, l, $1 > 1; return r.size(); }
auto sub f_map_sel_range(int n) { auto r = map $1 + 1, xrange(0, n), $1 > 1; return r.size(); }
auto sub f_hmap(list<int> l) { auto r = map {$1.toString(): $1}, l; return r.size(); }
auto sub f_hmap_keys(list<hash<auto>> l) { auto r = map {$1.k: $1.a}, l; return r.size(); }
auto sub f_hmap_range(int n) { auto r = map {$1.toString(): $1}, xrange(0, n); return r.size(); }
auto sub f_hmap_sel(list<int> l) { auto r = map {$1.toString(): $1}, l, $1 > 1; return r.size(); }
auto sub f_hmap_sel_range(int n) { auto r = map {$1.toString(): $1}, xrange(0, n), $1 > 1; return r.size(); }
auto sub f_select(list<int> l) { auto r = select l, $1 % 2; return r.size(); }
auto sub f_select_pos(list<int> l) { auto r = select l, $1 > 0; return r.size(); }
auto sub f_select_pos_f(list<float> l) { auto r = select l, $1 > 0.0; return r.size(); }
auto sub f_select_key(list<hash<string, int>> l) { auto r = select l, $1.a > 0; return r.size(); }
auto sub f_select_range(int n) { auto r = select xrange(0, n), $1 % 2; return r.size(); }
auto sub f_foldl_sum(list<int> l) { auto r = foldl $1 + $2, l; return r; }
auto sub f_foldl_sum_f(list<float> l) { auto r = foldl $1 + $2, l; return r; }
auto sub f_foldl_max(list<int> l) { auto r = foldl max($1, $2), l; return r; }
auto sub f_foldl_any(list<auto> l) { auto r = foldl $1 + $2 + 1, l; return r; }
auto sub f_foldl_range(int n) { auto r = foldl $1 + $2, xrange(0, n); return r; }
auto sub f_foldl_iter(int n) { auto r = foldl $1 + $2, new It(n); return r; }
auto sub f_foldr_diff(list<int> l) { auto r = foldr $1 - $2, l; return r; }
auto sub f_foldr_sum(list<int> l) { auto r = foldr $1 + $2, l; return r; }
auto sub f_foldr_expr(list<int> l) { auto r = foldr $1 + $2 + 1, l; return r; }
auto sub f_foldr_expr_f(list<float> l) { auto r = foldr $1 + $2 + 1.0, l; return r; }
auto sub f_foldr_any(list<auto> l) { auto r = foldr $1 + $2 + 1, l; return r; }
# accumulators that are not numbers
auto sub f_foldl_text(list<int> l) { auto r = foldl $1 + "," + $2, l; return r.split(",").size(); }
auto sub f_foldr_text(list<int> l) { auto r = foldr $1 + "," + $2, l; return r.split(",").size(); }
auto sub f_foldl_list(list<list<int>> l) { auto r = foldl $1 + $2, l; return r.size(); }
auto sub f_foldr_list(list<list<int>> l) { auto r = foldr $1 + $2, l; return r.size(); }
auto sub f_foldr_iter(list<int> l) { return foldr $1 + $2, new ListIterator(l); }
auto sub f_chain_fold_map(list<int> l) { auto r = foldl $1 + $2, (map $1 * 2, l); return r; }
auto sub f_chain_fold_mapsel(list<int> l) { auto r = foldl $1 + $2, (map $1 * 2, l, $1 > 0); return r; }
auto sub f_chain_fold_sel(list<int> l) { auto r = foldl $1 + $2, (select l, $1 % 2); return r; }
auto sub f_chain_map_sel(list<int> l) { auto r = map $1 * 2, (select l, $1 % 2); return r.size(); }
auto sub f_chain_map_map(int n) { auto r = map $1 * 2, (map $1 + 1, xrange(0, n)); return r.size(); }
auto sub f_chain_map_take(list<int> l) { auto r = map $1 * 2, (take 300, l); return r.size(); }
auto sub f_chain_map_drop(list<int> l) { auto r = map $1 * 2, (drop 20, l); return r.size(); }
auto sub f_chain_map_takewhile(list<int> l) { auto r = map $1 * 2, (takewhile $1 < 1000, l); return r.size(); }
auto sub f_chain_first_map(list<int> l) { auto r = first $1 < 0, (map $1 * 2, l); return r.typeCode(); }
auto sub f_chain_map_drop0(list<int> l) { auto r = map $1 * 2, (drop 0, l); return r.size(); }
auto sub f_chain_selectors(list<int> l) { auto r = map $1 + 1, (select l[0..49, 50..(l.size() - 1)], $1 > 0); return r.size(); }
# iterator without a position (qore#10249)
auto sub f_map_nopos_iter(NoPosIt it) { auto r = map $1 + 1, it; return r.size(); }
auto sub f_select_nopos_iter(NoPosIt it) { auto r = select it, $1 % 2; return r.size(); }
auto sub f_foldl_nopos_iter(NoPosIt it) { auto r = foldl $1 + $2, it; return r; }
auto sub f_hmap_nopos_iter(NoPosIt it) { auto r = map {$1.toString(): $1}, it; return r.size(); }
auto sub f_chain_nopos_iter(NoPosIt it) { auto r = map $1 * 2, (select it, $1 > 0); return r.size(); }
# nested loops over iterators and lists (qore#10249)
auto sub f_nested_outer_iter(NoPosIt it) { auto r = map (map $1 + 1, new It(2)).size(), it; return r.size(); }
auto sub f_nested_inner_iter(NoPosIt it) { auto r = map (foldl $1 + $2, it), NoPosIt::of2(); return r.size(); }
auto sub f_nested_list_iter(list<int> l) { auto r = map (foldl $1 + $2, NoPosIt::of2()), l; return r.size(); }
# more than 1000 calls before the 99th element
auto sub f_nested_calls(NoPosIt it) { auto r = map (map $1 + 1, NoPosIt::of3()).size(), it; return r.size(); }
# body that never calls anything (qore#10249)
auto sub f_nocall_map_list(list<int> l) { auto r = map ($1 * 3 + 1), l; return r.size(); }
auto sub f_nocall_map_iter(NoPosIt it) { auto r = map ($1 * 3 + 1), it; return r.size(); }
auto sub f_nocall_select_iter(NoPosIt it) { auto r = select it, ($1 & 1) == 1; return r.size(); }
auto sub f_nocall_foldl_list(list<int> l) { auto r = foldl ($1 + $2 * 2), l; return r; }
auto sub f_nocall_foldl_iter(NoPosIt it) { auto r = foldl ($1 + $2 * 2), it; return r; }
# sources that are operators but count no elements: the operator that takes the elements counts them (qore#10378)
auto sub s_map_range(int n) { auto r = map $1, 1..n; return r.size(); }
auto sub s_mapsel_range(int n) { auto r = map $1, 1..n, $1 >= 0; return r.size(); }
auto sub s_select_range(int n) { auto r = select (1..n), $1 >= 0; return r.size(); }
auto sub s_foldl_range(int n) { auto r = foldl $1 + $2, (1..n); return r; }
auto sub s_take_range(int n) { auto r = map $1, (take 300, 1..n); return r.size(); }
auto sub s_map_keys(hash<auto> h) { auto r = map $1, keys h; return r.size(); }
auto sub s_mapsel_keys(hash<auto> h) { auto r = map $1, keys h, $1 != ""; return r.size(); }
auto sub s_select_keys(hash<auto> h) { auto r = select (keys h), $1 != ""; return r.size(); }
auto sub s_foldl_keys(hash<auto> h) { auto r = foldl $1.size() > $2.size() ? $1 : $2, keys h; return r.size(); }
auto sub s_take_keys(hash<auto> h) { auto r = map $1, (take 300, keys h); return r.size(); }
auto sub s_map_slice(list<int> l) { auto r = map $1, l[0..]; return r.size(); }
auto sub s_mapsel_slice(list<int> l) { auto r = map $1, l[0..], $1 >= 0; return r.size(); }
auto sub s_select_slice(list<int> l) { auto r = select (l[0..]), $1 >= 0; return r.size(); }
auto sub s_foldl_slice(list<int> l) { auto r = foldl $1 + $2, (l[0..]); return r; }
auto sub s_take_slice(list<int> l) { auto r = map $1, (take 300, l[0..]); return r.size(); }
auto sub s_map_index(list<int> l) { list<int> x = 0..l.size() - 1; auto r = map $1, l[x]; return r.size(); }
auto sub s_mapsel_index(list<int> l) { list<int> x = 0..l.size() - 1; auto r = map $1, l[x], $1 >= 0; return r.size(); }
auto sub s_select_index(list<int> l) { list<int> x = 0..l.size() - 1; auto r = select (l[x]), $1 >= 0; return r.size(); }
auto sub s_foldl_index(list<int> l) { list<int> x = 0..l.size() - 1; auto r = foldl $1 + $2, (l[x]); return r; }
auto sub s_take_index(list<int> l) { list<int> x = 0..l.size() - 1; auto r = map $1, (take 300, l[x]); return r.size(); }
auto sub s_map_multi(list<int> l) { auto r = map $1, l[0, 1..l.size() - 1]; return r.size(); }
auto sub s_mapsel_multi(list<int> l) { auto r = map $1, l[0, 1..l.size() - 1], $1 >= 0; return r.size(); }
auto sub s_select_multi(list<int> l) { auto r = select (l[0, 1..l.size() - 1]), $1 >= 0; return r.size(); }
auto sub s_foldl_multi(list<int> l) { auto r = foldl $1 + $2, (l[0, 1..l.size() - 1]); return r; }
auto sub s_take_multi(list<int> l) { auto r = map $1, (take 300, l[0, 1..l.size() - 1]); return r.size(); }
auto sub s_map_neg(list<int> l) { auto r = map $1, l[-l.size()..-1]; return r.size(); }
auto sub s_mapsel_neg(list<int> l) { auto r = map $1, l[-l.size()..-1], $1 >= 0; return r.size(); }
auto sub s_select_neg(list<int> l) { auto r = select (l[-l.size()..-1]), $1 >= 0; return r.size(); }
auto sub s_foldl_neg(list<int> l) { auto r = foldl $1 + $2, (l[-l.size()..-1]); return r; }
auto sub s_take_neg(list<int> l) { auto r = map $1, (take 300, l[-l.size()..-1]); return r.size(); }
auto sub s_map_iter(list<int> l) { auto r = map $1, (iterate l); return r.size(); }
auto sub s_mapsel_iter(list<int> l) { auto r = map $1, (iterate l), $1 >= 0; return r.size(); }
auto sub s_select_iter(list<int> l) { auto r = select ((iterate l)), $1 >= 0; return r.size(); }
auto sub s_foldl_iter(list<int> l) { auto r = foldl $1 + $2, ((iterate l)); return r; }
auto sub s_take_iter(list<int> l) { auto r = map $1, (take 300, (iterate l)); return r.size(); }
auto sub s_map_iter_int(int n) { auto r = map $1, (iterate n); return r.size(); }
auto sub s_mapsel_iter_int(int n) { auto r = map $1, (iterate n), $1 >= 0; return r.size(); }
auto sub s_select_iter_int(int n) { auto r = select ((iterate n)), $1 >= 0; return r.size(); }
auto sub s_foldl_iter_int(int n) { auto r = foldl $1 + $2, ((iterate n)); return r; }
auto sub s_take_iter_int(int n) { auto r = map $1, (take 300, (iterate n)); return r.size(); }
auto sub s_void_range(int n) { int c = 0; map ++c, 1..n; return c; }
auto sub s_hmap_range(int n) { auto r = map {$1.toString(): $1}, 1..n; return r.size(); }
auto sub s_drop_range(int n) { auto r = map $1, (drop 20, 1..n); return r.size(); }
auto sub s_foldr_range(int n) { auto r = foldr $1 + $2, 1..n; return r; }
auto sub s_first_range(int n) { auto r = first $1 < 0, 1..n; return r.typeCode(); }
auto sub s_takewhile_range(int n) { auto r = map $1, (takewhile $1 < 1000, 1..n); return r.size(); }
auto sub s_three(int n) { auto r = map $1, (map $1, (select 1..n, $1 > 0)); return r.size(); }
auto sub s_reject_all(int n) { auto r = map $1, (select 1..n, $1 < 0); return r.size(); }
auto sub s_terminal_list(list<int> l) { auto r = map $1, (take 300, (first $1.size() > 1, (l, l))); return r.size(); }
auto sub s_string(string s) { auto r = map $1, s[0, 1..s.size() - 1]; return r.size(); }
auto sub f_in_try(list<int> l) { try { auto r = map $1 + 1, l; return r.size(); } catch (hash<ExceptionInfo> ex) { throw ex.err, "in the handler: " + ex.desc; } }
auto sub f_fold_try(list<int> l) { try { auto r = foldl $1 + $2, l; return r; } catch (hash<ExceptionInfo> ex) { throw ex.err, "in the handler: " + ex.desc; } }
auto sub f_key_try(list<hash<string, int>> l) { try { auto r = map $1.a, l; return r.size(); } catch (hash<ExceptionInfo> ex) { throw ex.err, "in the handler: " + ex.desc; } }

class Own inherits TrustedOps::Base { public int own(list<auto> l) { list<auto> r = map $1.toString(), l; return r.size(); } }
auto sub t_function(list<int> l) { return TrustedOps::mapped(l); }
auto sub t_native(list<int> l) { return TrustedOps::summed(l); }
auto sub t_inherited(list<int> l) { return new Own().mapped(l); }
auto sub t_own_method(list<int> l) { return new Own().own(l); }
auto sub t_own_closure(list<int> l) { return TrustedOps::call(auto sub (list<int> x) { list<auto> r = map $1 + 1, x; return r.size(); }, l); }
auto sub t_own_sum_closure(list<int> l) { return TrustedOps::call(auto sub (list<int> x) { return foldl $1 + $2, x; }, l); }
auto sub t_call(code c, auto arg) { return c(arg); }
sub t_spin(list<int> l, code report) { TrustedOps::spin(l, report); }
auto sub t_defer(list<int> l) { return map $1 + 1, l; }
auto sub t_range(int n) { return (map $1, xrange(1, n), $1 < 0).size(); }
auto sub t_sum(list<int> l) { int n = 0; while (True) { n = foldl $1 + $2, l; } return n; }
auto sub t_count(list<int> l, code tick) { list<auto> r = map tick($1), l; return r.size(); }
auto sub t_count_fold(list<int> l, code tick) { return foldl tick($2), l; }
auto sub t_count_foldr(list<int> l, code tick) { return foldr tick($2), l; }
auto sub t_count_select(list<int> l, code tick) { list<auto> r = select l, tick($1) > 0; return r.size(); }
auto sub t_count_hash(list<int> l, code tick) { hash<auto> r = map {"k" + tick($1): 1}, l; return r.size(); }
auto sub t_count_chain(list<int> l, code tick) { return foldl $1 + $2, (map tick($1), l, $1 > 0); }
# the same operator twice in one call
auto sub t_count_again(list<int> l, code tick) { int n = 0; for (int i = 0; i < 2; ++i) { n += (map tick($1), l).size(); } return n; }
auto sub t_count_fold_again(list<int> l, code tick) { int n = 0; for (int i = 0; i < 2; ++i) { n += foldl tick($2), l; } return n; }
auto sub t_count_nopos_iter(list<int> l, code tick) { list<auto> r = map tick($1), new NoPosIt(l.size()); return r.size(); }
auto sub t_count_nopos_fold(list<int> l, code tick) { return foldl tick($2), new NoPosIt(l.size()); }
auto sub t_count_nested(list<int> l, code tick) { list<auto> r = map (map $1 + 1, NoPosIt::of3()).size() + tick($1), new NoPosIt(l.size()); return r.size(); }
sub t_count_foreach(list<int> l, code tick) { foreach auto i in (map tick($1), l) { } }
sub t_count_foreach_none(list<int> l, code tick) { foreach auto i in (select l, tick($1) < 0) { } }
sub t_nocall_range_map(int n) { map ($1 * 3 + 1), xrange(0, n); }
auto sub t_nocall_range_fold(int n) { return foldl ($1 + $2 * 2), xrange(0, n); }
sub t_cancel_nopos_iter(Counter waiting) {
    waiting.dec();
    foreach int x in (map $1 + 1, new NoPosInfIt()) { }
}
sub t_cancel_nested(Counter waiting) {
    waiting.dec();
    foreach int x in (new NoPosInfIt()) {
        list<int> r = map $1 + 1, NoPosIt::of3();
    }
}
int sub t_cancel_nocall(Counter waiting) {
    waiting.dec();
    int n = 0;
    foreach int x in (map ($1 * 3 + 1), xrange(0, 2000000000)) {
        n += x;
    }
    return n;
}
auto sub t_sort(list<auto> l) { list<auto> r = sort(l); return r.size() + " " + l[0]; }
auto sub t_sort_code(list<auto> l) { list<auto> r = sort(l, int sub (auto a, auto b) { return a <=> b; }); return r.size() + " " + l[0]; }
sub t_wait(list<int> l, code report, Counter waiting, Queue never) {
    on_exit { list<auto> r = map $1 + 1, l; report("on_exit " + r.size() + " sum " + (foldl $1 + $2, l)); }
    waiting.dec();
    never.get();
}
sub t_on_exit(list<int> l, code report) {
    on_exit { list<auto> r = map $1 + 1, l; report("on_exit " + r.size()); }
    report("body");
}
auto sub t_trusted_closure(list<int> l) { return TrustedOps::maker()(l); }
auto sub t_trusted_sum_closure(list<int> l) { return TrustedOps::sum_maker()(l); }
# a class that a Program of the host imports: its methods run there
public class OwnShared { public int total(list<int> l) { list<auto> r = map $1 + 1, l; return r.size() + (foldl $1 + $2, l); } }
sub t_export(Program target) { target.importClass("OwnShared"); }
