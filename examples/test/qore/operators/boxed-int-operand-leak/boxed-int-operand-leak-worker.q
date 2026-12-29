# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# gives an integer outside of the inline 48-bit range, which needs a node of its own, to the operators and statements
# that borrow their operand, and prints for each how many of these nodes it left behind (dbg_get_live_bigint_count()),
# which boxed-int-operand-leak.qtest checks
%modern

const Big = 1 << 60;
const Calls = 10;

our int global = 0;

auto sub op_select(int b) {
    return select b, True;
}

auto sub op_map_select(int b) {
    return map $1, b, True;
}

auto sub op_map(int b) {
    return map $1, b;
}

auto sub op_map_of_select(int b) {
    return map $1 + 1, (select b, $1 > 5);
}

auto sub op_foldl(int b) {
    return foldl $1 + $2, b;
}

auto sub op_foldr(int b) {
    return foldr $1 + $2, b;
}

auto sub op_first(int b) {
    return first $1 > 1, b;
}

auto sub op_any(int b) {
    return any $1 > 1, b;
}

auto sub op_all(int b) {
    return all $1 > 1, b;
}

auto sub op_takewhile(int b) {
    return takewhile $1 > 1, b;
}

auto sub op_hash_map(int b) {
    return map {"a": $1}, b;
}

auto sub op_hash_map_native(int b) {
    return map {$1: b + $1}, (1, 2);
}

auto sub op_foreach_auto(int b) {
    int r = 0;
    foreach auto x in (b) {
        r += x - b;
    }
    return r;
}

auto sub op_foreach_int(int b) {
    int r = 0;
    foreach int x in (b) {
        r += x - b;
    }
    return r;
}

auto sub op_foreach_break(int b) {
    foreach auto x in (b) {
        break;
    }
    return 0;
}

auto sub op_foreach_reference(int b) {
    list<int> l = (1, 2);
    foreach int x in (\l) {
        x = b + 1;
    }
    return l[1] - b;
}

auto sub op_assign_global(int b) {
    global = b + 1;
    global = 0;
    return 0;
}

auto sub op_exception(int b) {
    try {
        foreach auto x in (b) {
            throw "TEST";
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return 0;
}

# small enough to be compiled into its caller, where the index is a native integer
auto sub element_at(list<auto> l, int i) {
    return l[i];
}

auto sub op_list_index(int b) {
    list<auto> l = (1, "two", 3);
    auto x = element_at(l, b);
    return exists x ? 1 : 0;
}

# the maps to a hash over a list of large integers whose values are native integers (qore#10095)
int sub one() {
    return "1".toInt();
}

list<int> sub big_list(int b) {
    return (b * one(), b + 1, b + 2);
}

int sub odd_raises(int i) {
    if (i & 1) {
        throw "TEST";
    }
    return i;
}

auto sub op_hash_map_list(int b) {
    list<int> l = big_list(b);
    int z = 0;
    return (map {string($1): $1 + z}, l).size();
}

auto sub op_hash_map_const_key(int b) {
    list<int> l = big_list(b);
    int z = 0;
    return (map {"a": $1 + z}, l).size();
}

auto sub op_hash_map_condition(int b) {
    list<int> l = big_list(b);
    int z = 0;
    return (map {string($1): $1 + z}, l, $1 > 5).size();
}

auto sub op_hash_map_big_key(int b) {
    list<int> l = big_list(b);
    int z = 0;
    return (map {($1 + z): $1 + z}, l).size();
}

auto sub op_hash_map_typed(int b) {
    list<int> l = big_list(b);
    int z = 0;
    hash<string, int> h = map {string($1): $1 + z}, l;
    return h.size();
}

auto sub op_hash_map_key_exception(int b) {
    list<int> l = big_list(b);
    int z = 0;
    try {
        return (map {string(odd_raises($1)): $1 + z}, l).size();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

auto sub op_hash_map_value_exception(int b) {
    list<int> l = big_list(b);
    int z = 0;
    try {
        return (map {($1 + z): odd_raises($1) + z}, l).size();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# makes the calls in a function of its own, whose last arguments are released when it returns
sub make_calls(code c) {
    for (int i = 0; i < Calls; ++i) {
        c(Big + i);
    }
}

sub check(string name, code c) {
    # the first calls create what the function keeps
    make_calls(c);
    int before = dbg_get_live_bigint_count();
    make_calls(c);
    printf("%s: %d\n", name, dbg_get_live_bigint_count() - before);
}

check("select", \op_select());
check("map_select", \op_map_select());
check("map", \op_map());
check("map_of_select", \op_map_of_select());
check("foldl", \op_foldl());
check("foldr", \op_foldr());
check("first", \op_first());
check("any", \op_any());
check("all", \op_all());
check("takewhile", \op_takewhile());
check("hash_map", \op_hash_map());
check("hash_map_native", \op_hash_map_native());
check("foreach_auto", \op_foreach_auto());
check("foreach_int", \op_foreach_int());
check("foreach_break", \op_foreach_break());
check("foreach_reference", \op_foreach_reference());
check("assign_global", \op_assign_global());
check("exception", \op_exception());
check("list_index", \op_list_index());
check("hash_map_list", \op_hash_map_list());
check("hash_map_const_key", \op_hash_map_const_key());
check("hash_map_condition", \op_hash_map_condition());
check("hash_map_big_key", \op_hash_map_big_key());
check("hash_map_typed", \op_hash_map_typed());
check("hash_map_key_exception", \op_hash_map_key_exception());
check("hash_map_value_exception", \op_hash_map_value_exception());
