# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the results of the integer operations whose results do not fit in an integer, one "<label>: <value>" line
# for each, three times, so that tiered execution runs native code (qore#8330)
%modern
# the cases of the legacy range options parse code with them in a Program of their own
%no-child-restrictions

class Holder {
    public {
        int i;
        auto a;
    }
}

int sub typed_add(int a, int b) {
    return a + b;
}

int sub typed_sub(int a, int b) {
    return a - b;
}

int sub typed_mul(int a, int b) {
    return a * b;
}

int sub typed_neg(int a) {
    return -a;
}

int sub typed_shl(int a, int b) {
    return a << b;
}

int sub typed_shr(int a, int b) {
    return a >> b;
}

auto sub untyped_add(auto a, auto b) {
    return a + b;
}

auto sub untyped_sub(auto a, auto b) {
    return a - b;
}

auto sub untyped_mul(auto a, auto b) {
    return a * b;
}

auto sub untyped_neg(auto a) {
    return -a;
}

auto sub untyped_shl(auto a, auto b) {
    return a << b;
}

auto sub untyped_shr(auto a, auto b) {
    return a >> b;
}

int sub add_assign(int a, int b) {
    a += b;
    return a;
}

int sub sub_assign(int a, int b) {
    a -= b;
    return a;
}

int sub mul_assign(int a, int b) {
    a *= b;
    return a;
}

int sub shl_assign(int a, int b) {
    a <<= b;
    return a;
}

int sub shr_assign(int a, int b) {
    a >>= b;
    return a;
}

auto sub untyped_add_assign(auto a, auto b) {
    a += b;
    return a;
}

auto sub untyped_sub_assign(auto a, auto b) {
    a -= b;
    return a;
}

auto sub untyped_mul_assign(auto a, auto b) {
    a *= b;
    return a;
}

auto sub untyped_shl_assign(auto a, auto b) {
    a <<= b;
    return a;
}

auto sub untyped_shr_assign(auto a, auto b) {
    a >>= b;
    return a;
}

#! subtracts from an lvalue with no value: the result is the negated operand
auto sub nothing_sub_assign(auto b) {
    auto a;
    a -= b;
    return a;
}

list<int> sub increments(int a) {
    int pre = a;
    int post = a;
    int pre_dec = a;
    int post_dec = a;
    int r0 = ++pre;
    int r1 = post++;
    int r2 = --pre_dec;
    int r3 = post_dec--;
    return (r0, r1, post, r2, r3, post_dec);
}

list<auto> sub untyped_increments(auto a) {
    auto pre = a;
    auto post = a;
    auto pre_dec = a;
    auto post_dec = a;
    auto r0 = ++pre;
    auto r1 = post++;
    auto r2 = --pre_dec;
    auto r3 = post_dec--;
    return (r0, r1, post, r2, r3, post_dec);
}

hash<auto> sub member_ops(int max, int min) {
    hash<auto> h = {"add": max, "sub": min, "mul": max, "inc": max, "dec": min, "shl": 1, "shr": min};
    h.add += 1;
    h.sub -= 1;
    h.mul *= 2;
    h.inc++;
    h.dec--;
    h.shl <<= 65;
    h.shr >>= 64;
    h.neg -= min;
    return h;
}

list<auto> sub object_member_ops(int max, int min) {
    Holder o();
    o.i = max;
    o.i += 1;
    int i0 = o.i;
    o.i = min;
    o.i--;
    int i1 = o.i;
    o.i = max;
    o.i *= 2;
    int i2 = o.i;
    o.a = max;
    ++o.a;
    auto a0 = o.a;
    o.a = min;
    o.a -= 1;
    return (i0, i1, i2, a0, o.a);
}

int sub closure_increment(int max) {
    int c = max;
    code f = int sub () { return ++c; };
    return f();
}

#! returns the result of a binary integer operation on buffers, or the error it raises
auto sub buffer_op(string op, int a, int b) {
    buffer<int64> l = new buffer<int64>((a,));
    buffer<int64> r = new buffer<int64>((b,));
    buffer<int64> res;
    switch (op) {
        case "+": res = l + r; break;
        case "-": res = l - r; break;
        case "*": res = l * r; break;
    }
    return res.toList()[0];
}

list<int> sub range_list(int start, int stop) {
    return start..stop;
}

list<int> sub range_foreach(int start, int stop) {
    list<int> rv = ();
    foreach int i in (start..stop) {
        rv += i;
        # a range that wraps never ends
        if (rv.size() > 4) {
            break;
        }
    }
    return rv;
}

list<int> sub range_map(int start, int stop) {
    return map $1, start..stop;
}

list<int> sub xrange_list(int start, int stop, int step) {
    list<int> rv = ();
    foreach int i in (xrange(start, stop, step)) {
        rv += i;
        # a range that wraps never ends
        if (rv.size() > 4) {
            break;
        }
    }
    return rv;
}

#! folds and maps of typed local lists, which the IR evaluates with its fused opcodes
hash<auto> sub fold_map_ops(int max, int min) {
    list<int> maxl = (max, 1);
    list<int> minl = (min, 1);
    list<int> two = (max, 2);
    list<int> rmin = (1, min);
    list<hash<string, int>> hl = ({"k": max},);
    int foldl_sum = foldl $1 + $2, maxl;
    int foldl_prod = foldl $1 * $2, two;
    int foldl_diff = foldl $1 - $2, minl;
    int foldr_sum = foldr $1 + $2, maxl;
    int foldr_prod = foldr $1 * $2, two;
    int foldr_diff = foldr $1 - $2, rmin;
    list<int> map_offset = map $1 + 1, maxl;
    list<int> map_scale = map $1 * 2, maxl;
    list<int> map_square = map $1 * $1, maxl;
    list<int> map_hash_key_offset = map $1.k + 1, hl;
    list<int> map_hash_key_scale = map $1.k * 2, hl;
    list<int> map_select_offset = select (map $1 + 1, maxl), $1 > 0;
    int map_foldl_sum_offset = foldl $1 + $2, (map $1 + 1, maxl);
    int map_foldl_sum_scale = foldl $1 + $2, (map $1 * 2, maxl);
    int map_foldl_sum_square = foldl $1 + $2, (map $1 * $1, maxl);
    int map_foldl_prod_scale = foldl $1 * $2, (map $1 * 2, maxl);
    return {
        "foldl-sum": foldl_sum,
        "foldl-prod": foldl_prod,
        "foldl-diff": foldl_diff,
        "foldr-sum": foldr_sum,
        "foldr-prod": foldr_prod,
        "foldr-diff": foldr_diff,
        "map-offset": map_offset,
        "map-scale": map_scale,
        "map-square": map_square,
        "map-hash-key-offset": map_hash_key_offset,
        "map-hash-key-scale": map_hash_key_scale,
        "map-select-offset": map_select_offset,
        "map-foldl-sum-offset": map_foldl_sum_offset,
        "map-foldl-sum-scale": map_foldl_sum_scale,
        "map-foldl-sum-square": map_foldl_sum_square,
        "map-foldl-prod-scale": map_foldl_prod_scale,
    };
}

#! calls f(MAXINT, MININT) in a program of its own that is parsed with legacy range options
auto sub run_legacy(int opts, string code) {
    Program p(PO_NEW_STYLE | opts);
    p.parse(code, "legacy-ranges");
    return p.callFunction("f", MAXINT, MININT);
}

#! the end of range() and xrange() is an element of the range with %broken-range (issue #4031)
const BrokenRangeCode = "auto sub f(int max, int min) {
    list<int> x = ();
    foreach int i in (xrange(max - 1, max)) {
        x += i;
        if (x.size() > 4) {
            break;
        }
    }
    return (range(max - 1, max), range(min + 1, min), range(max, max), x);
}";

#! a range of indices of a list is not limited to its elements with %broken-list-range
const BrokenListRangeCode = "auto sub f(int max, int min) {
    list<int> l = (1, 2, 3);
    int n = 0;
    foreach auto e in (l[(max - 1)..max]) {
        if (++n > 4) {
            break;
        }
    }
    return (l[(max - 1)..max].size(), n);
}";

string sub run(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s", ex.err, ex.desc);
    }
}

int max = MAXINT;
int min = MININT;
auto amax = MAXINT;
auto amin = MININT;

for (int round = 0; round < 3; ++round) {
    hash<string, code> cases = {
        "add": auto sub () { return typed_add(max, 1); },
        "sub": auto sub () { return typed_sub(min, 1); },
        "mul": auto sub () { return typed_mul(max, 2); },
        "mul-min": auto sub () { return typed_mul(min, -1); },
        "neg": auto sub () { return typed_neg(min); },
        "shl-64": auto sub () { return typed_shl(1, 64); },
        "shl-65": auto sub () { return typed_shl(1, 65); },
        "shl-neg": auto sub () { return typed_shl(1, -1); },
        "shl-63": auto sub () { return typed_shl(-1, 63); },
        "shr-64": auto sub () { return typed_shr(min, 64); },
        "shr-100": auto sub () { return typed_shr(-1, 100); },
        "shr-neg": auto sub () { return typed_shr(8, -1); },
        "shr-63": auto sub () { return typed_shr(min, 63); },
        "untyped-add": auto sub () { return untyped_add(amax, 1); },
        "untyped-sub": auto sub () { return untyped_sub(amin, 1); },
        "untyped-mul": auto sub () { return untyped_mul(amax, 2); },
        "untyped-neg": auto sub () { return untyped_neg(amin); },
        "untyped-shl": auto sub () { return untyped_shl(1, 65); },
        "untyped-shr": auto sub () { return untyped_shr(amin, 64); },
        "add-assign": auto sub () { return add_assign(max, 1); },
        "sub-assign": auto sub () { return sub_assign(min, 1); },
        "mul-assign": auto sub () { return mul_assign(max, 2); },
        "shl-assign": auto sub () { return shl_assign(1, 65); },
        "shr-assign": auto sub () { return shr_assign(min, 64); },
        "untyped-add-assign": auto sub () { return untyped_add_assign(amax, 1); },
        "untyped-sub-assign": auto sub () { return untyped_sub_assign(amin, 1); },
        "untyped-mul-assign": auto sub () { return untyped_mul_assign(amax, 2); },
        "untyped-shl-assign": auto sub () { return untyped_shl_assign(1, 65); },
        "untyped-shr-assign": auto sub () { return untyped_shr_assign(amin, 64); },
        "nothing-sub-assign": auto sub () { return nothing_sub_assign(min); },
        "increments-max": auto sub () { return increments(max); },
        "increments-min": auto sub () { return increments(min); },
        "untyped-increments-max": auto sub () { return untyped_increments(amax); },
        "untyped-increments-min": auto sub () { return untyped_increments(amin); },
        "member-ops": auto sub () { return member_ops(max, min); },
        "object-member-ops": auto sub () { return object_member_ops(max, min); },
        "closure-increment": auto sub () { return closure_increment(max); },
        "abs": auto sub () { return abs(min); },
        "abs-method": auto sub () { return min.abs(); },
        "to-base-16": auto sub () { return min.toBase(16); },
        "to-base-2": auto sub () { return min.toBase(2); },
        "to-base-36": auto sub () { return min.toBase(36); },
        "to-base-max": auto sub () { return max.toBase(36); },
        "fold-map": auto sub () { return fold_map_ops(max, min); },
        "broken-range": auto sub () { return run_legacy(PO_BROKEN_RANGE, BrokenRangeCode); },
        "broken-list-range": auto sub () { return run_legacy(PO_BROKEN_LIST_RANGE, BrokenListRangeCode); },
        "buffer-add": auto sub () { return buffer_op("+", max, 1); },
        "buffer-sum": auto sub () { return (new buffer<int64>((max, 1))).sum(); },
        "buffer-sub": auto sub () { return buffer_op("-", min, 1); },
        "buffer-mul": auto sub () { return buffer_op("*", max, 2); },
        "range-max": auto sub () { return range_list(max - 1, max); },
        "range-min": auto sub () { return range_list(min + 1, min); },
        "range-max-one": auto sub () { return range_list(max, max); },
        "range-min-one": auto sub () { return range_list(min, min); },
        "range-foreach-max": auto sub () { return range_foreach(max - 1, max); },
        "range-foreach-min": auto sub () { return range_foreach(min + 1, min); },
        "range-map-max": auto sub () { return range_map(max - 1, max); },
        "range-map-min": auto sub () { return range_map(min + 1, min); },
        "range-step-max": auto sub () { return range(max - 2, max, 5); },
        "range-step-min": auto sub () { return range(min + 2, min, 5); },
        "range-step-span": auto sub () { return range(min, max, max); },
        "range-all-step": auto sub () { return range(min, max, max).size(); },
        "xrange-step-max": auto sub () { return xrange_list(max - 2, max, 5); },
        "xrange-step-min": auto sub () { return xrange_list(min + 2, min, 5); },
        "xrange-end-max": auto sub () { return xrange_list(max - 1, max, 1); },
        "xrange-span": auto sub () { return xrange_list(min, max, max); },
    };
    foreach hash<auto> i in (cases.pairIterator()) {
        printf("%s: %s\n", i.key, run(i.value));
    }
}
