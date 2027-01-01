#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# map, map with select and the hash forms over a variable of an auto type, whose expression is a cast (qore#9916): the
# result has the type that the cast names, also if there is no value.  Each row stands beside its twin ("... twin"), the
# same code with a source whose type the parser does not know.  See ../declared-auto-types.qtest

%modern

# a value of a type that the parser does not know
auto sub any(auto v) {
    return v;
}

string sub scalar(list<auto> values) {
    list<auto> l = ();
    l = values;
    return sprintf("%s %s %s %s", (map cast<int>($1), l).fullType(), (map cast<int>($1), l, exists $1).fullType(),
        (map {"k" + $#: cast<int>($1)}, l).fullType(), (map {"k" + $#: cast<int>($1)}, l, exists $1).fullType());
}

string sub scalar_twin(list<auto> values) {
    return sprintf("%s %s %s %s", (map cast<int>($1), any(values)).fullType(),
        (map cast<int>($1), any(values), exists $1).fullType(),
        (map {"k" + $#: cast<int>($1)}, any(values)).fullType(),
        (map {"k" + $#: cast<int>($1)}, any(values), exists $1).fullType());
}

string sub scalar_empty() {
    list<auto> l = ();
    return sprintf("%s %s %s %s", (map cast<int>($1), l).fullType(), (map cast<int>($1), l, exists $1).fullType(),
        (map {"k" + $#: cast<int>($1)}, l).fullType(), (map {"k" + $#: cast<int>($1)}, l, exists $1).fullType());
}

string sub or_nothing_empty() {
    list<auto> l = ();
    return sprintf("%s %s", (map cast<*int>($1), l).fullType(), (map {"k" + $#: cast<*int>($1)}, l).fullType());
}

string sub or_nothing_empty_twin() {
    return sprintf("%s %s", (map cast<*int>($1), any(())).fullType(),
        (map {"k" + $#: cast<*int>($1)}, any(())).fullType());
}

string sub containers_empty() {
    list<auto> l = ();
    return sprintf("%s %s %s", (map cast<list<int>>($1), l).fullType(),
        (map cast<hash<string, int>>($1), l).fullType(), (map cast<hash<ExceptionInfo>>($1), l).fullType());
}

string sub containers_empty_twin() {
    return sprintf("%s %s %s", (map cast<list<int>>($1), any(())).fullType(),
        (map cast<hash<string, int>>($1), any(())).fullType(),
        (map cast<hash<ExceptionInfo>>($1), any(())).fullType());
}

# a cast of a cast has the type that the outer one names
string sub nested(list<auto> values) {
    list<auto> l = ();
    l = values;
    return sprintf("%s %s %s", (map cast<float>(cast<int>($1)), l).fullType(),
        (map cast<*string>(cast<*int>($1)), l).fullType(),
        (map {"k" + $#: cast<string>(cast<int>($1))}, l).fullType());
}

string sub nested_twin(list<auto> values) {
    return sprintf("%s %s %s", (map cast<float>(cast<int>($1)), any(values)).fullType(),
        (map cast<*string>(cast<*int>($1)), any(values)).fullType(),
        (map {"k" + $#: cast<string>(cast<int>($1))}, any(values)).fullType());
}

# the type that the cast names has no element type: the values have one of their own
string sub no_element_type(list<auto> lists, list<auto> hashes) {
    list<auto> l = ();
    l = lists;
    list<auto> h = ();
    h = hashes;
    return sprintf("%s %s %s", (map cast<list>($1), l).fullType(), (map cast<hash>($1), h).fullType(),
        (map {"k" + $#: cast<list>($1)}, l).fullType());
}

string sub no_element_type_twin(list<auto> lists, list<auto> hashes) {
    return sprintf("%s %s %s", (map cast<list>($1), any(lists)).fullType(),
        (map cast<hash>($1), any(hashes)).fullType(), (map {"k" + $#: cast<list>($1)}, any(lists)).fullType());
}

# without a cast the type of an empty result is not known
string sub no_cast_empty() {
    list<auto> l = ();
    l = (1, 2);
    l = ();
    return (map $1, l).fullType();
}

printf("cast in map, values: %s\n", scalar(("1", 2.5)));
printf("cast in map, values, twin: %s\n", scalar_twin(("1", 2.5)));
printf("cast in map, no value: %s\n", scalar_empty());
printf("cast in map, no value, twin: %s\n", scalar_twin(()));
printf("or-nothing cast in map, no value: %s\n", or_nothing_empty());
printf("or-nothing cast in map, no value, twin: %s\n", or_nothing_empty_twin());
printf("cast to containers in map, no value: %s\n", containers_empty());
printf("cast to containers in map, no value, twin: %s\n", containers_empty_twin());
printf("cast of a cast in map, values: %s\n", nested(("1", 2.5)));
printf("cast of a cast in map, values, twin: %s\n", nested_twin(("1", 2.5)));
printf("cast of a cast in map, no value: %s\n", nested(()));
printf("cast of a cast in map, no value, twin: %s\n", nested_twin(()));
printf("cast to a type without an element type in map, values: %s\n",
    no_element_type(((1, 2), (3,)), ({"a": 1}, {"b": 2})));
printf("cast to a type without an element type in map, values, twin: %s\n",
    no_element_type_twin(((1, 2), (3,)), ({"a": 1}, {"b": 2})));
printf("cast to a type without an element type in map, no value: %s\n", no_element_type((), ()));
printf("cast to a type without an element type in map, no value, twin: %s\n", no_element_type_twin((), ()));
printf("no cast in map, no value: %s\n", no_cast_empty());
