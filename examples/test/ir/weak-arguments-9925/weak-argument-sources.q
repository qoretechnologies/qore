#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# map calls a function or a method with $1 when its source is an iterator or a select operator, whose declared element
# type proves nothing: the parameters declare a hash, a list, an object or a class, and the elements are given as they
# are and as weak references; weak-arguments-9925.qtest runs it in every execution mode, where its output must be that of
# the AST interpreter; the arguments are the number of rounds and "strong" to leave the weak references out

%modern
%allow-weak-references
%disable-all-warnings

class Item {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    int get() {
        return n;
    }
}

string sub hash_arg(hash<auto> h) { return sprintf("%y", h); }
string sub opt_hash(*hash<auto> h) { return sprintf("%y", h); }
string sub typed_hash(hash<string, int> h) { return sprintf("%d", h.a); }
string sub list_arg(list<auto> l) { return sprintf("%y", l); }
string sub opt_list(*list<auto> l) { return sprintf("%y", l); }
string sub typed_list(list<int> l) { return sprintf("%d", l[1]); }
string sub object_arg(object o) { return sprintf("item %d", o.get()); }
string sub class_arg(Item o) { return sprintf("item %d", o.get()); }
string sub opt_class(*Item o) { return sprintf("item %d", o.get()); }

class Calls {
    string hash_arg(hash<auto> h) { return sprintf("%y", h); }
    string list_arg(list<auto> l) { return sprintf("%y", l); }
    string object_arg(object o) { return sprintf("item %d", o.get()); }
    static string shash(hash<auto> h) { return sprintf("%y", h); }
    static string slist(list<auto> l) { return sprintf("%y", l); }
    static string sobject(object o) { return sprintf("item %d", o.get()); }
}

sub hashes(string label, auto l, Calls c) {
    printf("%s hash iterator %y\n", label, (map hash_arg($1), l.iterator()));
    printf("%s hash select %y\n", label, (map hash_arg($1), (select l, True)));
    printf("%s hash select iterator %y\n", label, (map hash_arg($1), (select l.iterator(), True)));
    printf("%s *hash iterator %y\n", label, (map opt_hash($1), l.iterator()));
    printf("%s *hash select %y\n", label, (map opt_hash($1), (select l, True)));
    printf("%s typed hash iterator %y\n", label, (map typed_hash($1), l.iterator()));
    printf("%s typed hash select %y\n", label, (map typed_hash($1), (select l, True)));
    printf("%s method hash iterator %y\n", label, (map c.hash_arg($1), l.iterator()));
    printf("%s method hash select %y\n", label, (map c.hash_arg($1), (select l, True)));
    printf("%s static hash iterator %y\n", label, (map Calls::shash($1), l.iterator()));
    printf("%s static hash select %y\n", label, (map Calls::shash($1), (select l, True)));
}

sub lists(string label, auto l, Calls c) {
    printf("%s list iterator %y\n", label, (map list_arg($1), l.iterator()));
    printf("%s list select %y\n", label, (map list_arg($1), (select l, True)));
    printf("%s list select iterator %y\n", label, (map list_arg($1), (select l.iterator(), True)));
    printf("%s *list iterator %y\n", label, (map opt_list($1), l.iterator()));
    printf("%s *list select %y\n", label, (map opt_list($1), (select l, True)));
    printf("%s typed list iterator %y\n", label, (map typed_list($1), l.iterator()));
    printf("%s typed list select %y\n", label, (map typed_list($1), (select l, True)));
    printf("%s method list iterator %y\n", label, (map c.list_arg($1), l.iterator()));
    printf("%s method list select %y\n", label, (map c.list_arg($1), (select l, True)));
    printf("%s static list iterator %y\n", label, (map Calls::slist($1), l.iterator()));
    printf("%s static list select %y\n", label, (map Calls::slist($1), (select l, True)));
}

sub objects(string label, auto l, Calls c) {
    printf("%s object iterator %y\n", label, (map object_arg($1), l.iterator()));
    printf("%s object select %y\n", label, (map object_arg($1), (select l, True)));
    printf("%s object select iterator %y\n", label, (map object_arg($1), (select l.iterator(), True)));
    printf("%s class iterator %y\n", label, (map class_arg($1), l.iterator()));
    printf("%s class select %y\n", label, (map class_arg($1), (select l, True)));
    printf("%s *class iterator %y\n", label, (map opt_class($1), l.iterator()));
    printf("%s *class select %y\n", label, (map opt_class($1), (select l, True)));
    printf("%s method object iterator %y\n", label, (map c.object_arg($1), l.iterator()));
    printf("%s method object select %y\n", label, (map c.object_arg($1), (select l, True)));
    printf("%s static object iterator %y\n", label, (map Calls::sobject($1), l.iterator()));
    printf("%s static object select %y\n", label, (map Calls::sobject($1), (select l, True)));
}

int rounds = ARGV[0].toInt();
bool strong_only = ARGV[1] == "strong";
Calls c();
for (int i = 0; i < rounds; ++i) {
    hash<string, int> h = {"a": i};
    list<int> k = (i, i + 1);
    Item o(i);
    hashes("strong", (h, h), c);
    lists("strong", (k, k), c);
    objects("strong", (o, o), c);
    if (strong_only) {
        continue;
    }
    list<auto!> weak_hash = (1, 2);
    weak_hash[0] := h;
    weak_hash[1] := h;
    list<auto!> weak_list = (1, "x");
    weak_list[0] := k;
    weak_list[1] := k;
    list<auto!> weak_object = (1, 2);
    weak_object[0] := o;
    weak_object[1] := o;
    hashes("weak", weak_hash, c);
    lists("weak", weak_list, c);
    objects("weak", weak_object, c);
}
