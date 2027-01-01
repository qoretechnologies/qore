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
printf("no cast in map, no value: %s\n", no_cast_empty());
