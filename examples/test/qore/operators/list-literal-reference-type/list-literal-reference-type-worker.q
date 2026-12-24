# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# makes list literals with references to untyped and typed variables before and after typed elements, and prints the
# type and the value of each list, which list-literal-reference-type.qtest checks
%modern

auto sub ref_first(auto v) { return (\v, 1); }
auto sub ref_first_strings(auto v) { return (\v, "b", "c"); }
auto sub ref_last(auto v) { return (1, \v); }
auto sub ref_between(auto v) { return (1, \v, 2); }
auto sub ref_only(auto v) { return (\v,); }
auto sub refs_first(auto v) { auto w = "w"; return (\v, \w, 1); }
auto sub typed_ref_first(int v) { return (\v, 1); }
auto sub no_ref() { return (1, 2); }
auto sub nothing_first(auto v) { return (v, 1); }

sub show(string name, auto l) {
    printf("%s: %s %d\n", name, l.fullType(), l.size());
}

show("ref first", ref_first("a"));
show("ref first, int", ref_first(7));
show("ref first, strings", ref_first_strings(7));
show("ref last", ref_last("a"));
show("ref between", ref_between("a"));
show("ref only", ref_only("a"));
show("refs first", refs_first("a"));
show("typed ref first", typed_ref_first(3));
show("no ref", no_ref());
show("nothing first", nothing_first(NOTHING));

# a value of another type can be stored in the list, as its type does not name the type of the later elements
sub store() {
    auto v = "a";
    auto l = (\v, 1);
    l[1] = "x";
    printf("store: %y\n", l[1]);
}
store();
