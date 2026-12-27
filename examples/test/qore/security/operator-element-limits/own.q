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
        case "ihashes": { list<hash<string, int>> l = (); for (int i = 1; i <= n; ++i) { hash<string, int> h{"a"} = i; l += h; } return l; }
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
sub t_count_foreach(list<int> l, code tick) { foreach auto i in (map tick($1), l) { } }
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
