#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# the IR of MapStageTempDtorException.qtest: the functional loops of values that cannot hold an object get no release
# check (a CheckException marked as a release check), and their containers no handler; the loops whose values can
# hold one get them (qore#6072)

%modern

class O {}
# an object whose destructor raises an exception
class D {
    public {
        int x = 1;
    }
    destructor() {
        throw "DTOR-D";
    }
}
int sub inc(int i) { return i + 1; }
list<int> l = (1, 2, 3);
list<float> lf = (1.0, 2.0);
list<string> ls = ("a", "b");
list<list<int>> ll = ((1, 2), (3, 4));
list<O> lo = (new O(),);
list<auto> la = (1, 2);
int t = 0;
auto x;

try {
    # values that cannot hold an object
    t += (map ($1, inc($1))[1], l).size();
    t += (map $1 * 2, (select l, inc($1) > 2)).size();
    t += foldl $1 + inc($2), l;
    t += (map {"k" + $1: $1}, l).size();
    # results stored in a local, floats, strings, lists of ints; a map over an iterator object (pairIterator()), whose
    # elements are not typed, or with a method call resolved at run time keeps its checks, as the call can return an
    # object
    x = (map $1 + 1, l);
    x = (map $1 * 2.0, lf);
    x = (map $1 + "x", ls);
    t += foldl $1 + $2.size(), ll;
    # in a try block, the element read of the map's expression takes the general form of the map, whose preheader
    # has a check; so does the hash map above, whose key is the general + (the two checks of this part)
    x = (map $1[0], ll);
    # a select and a fold over a list of ints, whose elements cannot hold an object
    x = (select l, $1 > 1);
    t += foldl $1 + $2, l;
} catch () {
}
printf("int try end\n");
# the same map and hash map outside a try block: no check
x = (map $1[0], ll);
t += (map {"k" + $1: $1}, l).size();
printf("int loops end\n");
try {
    # values that can hold an object
    x = (map (new O(), $1)[1], l);
} catch () {
}
printf("object loops end\n");
try {
    # a map of ints over a list of objects: the element can hold an object, so the loop checks for an exception after
    # the release of each element
    x = (map 1, lo);
} catch () {
}
printf("object list end\n");
try {
    # a map over a list of objects whose destructor raises: the loop checks for an exception after each element
    list<D> ld = (new D(),);
    x = (map $1.x, ld);
} catch () {
}
printf("object member end\n");
try {
    # a list<auto> that holds ints can hold an object: the loop checks for an exception after each element
    x = (map $1 + 1, la);
} catch () {
}
printf("auto list end\n");
