#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# Functions that store a value of a container, string or object type in a top-level variable and return it

%modern
class Ctor {
    private { int n; }
    constructor(int n0) { n = n0; seen = n0; }
    int getN() { return n; }
}
class Pair {
    private { string s; list<int> l; }
    constructor(string s0, list<int> l0) { s = s0; l = l0; sseen = s0; }
    string getS() { return s; }
    list<int> getL() { return l; }
}
int seen = 0;
string sseen = "";
list<int> li = ();
hash<string, int> hi = {};
*string os;
object ob;
date dt = 1970-01-01Z;

list<int> sub lid(list<int> x) { li = x; return x; }
list<int> sub lid2(list<int> x) { li = x; return li; }
list<int> sub lwrap(list<int> x) { return lid(x); }
list<int> sub lwrap2(list<int> x) { list<int> y = lid2(x); return y; }
hash<string, int> sub hid(hash<string, int> x) { hi = x; return x; }
hash<string, int> sub hid2(hash<string, int> x) { hi = x; return hi; }
string sub sid(string x) { sseen = x; return x; }
string sub sid2(string x) { sseen = x; return sseen; }
string sub swrap(string x) { return sid(x); }
string sub swrap2(string x) { return sid2(x); }
*string sub osid(*string x) { os = x; return x; }
object sub oid(object x) { ob = x; return x; }
date sub did(date x) { dt = x; return x; }
int sub f1() { Ctor c(5); return c.getN(); }
int sub f2(int i) { Ctor c(i); int k = c.getN(); return k + c.getN(); }
string sub f3(string i) { Pair c(i, (1, 2)); return c.getS() + c.getL().size(); }
list<int> sub f4(list<int> i) { int n = lid(i).size(); return lwrap(i); }
int sub f5(list<int> x) { return lid(x).size() + lwrap(x)[0]; }
string sub f6(string x) { return sid(x) + swrap(x + "1"); }

printf("%y %y\n", f1(), seen);
printf("%y %y\n", f2(6), seen);
printf("%y %y\n", f3("q"), sseen);
printf("%y %y\n", lid((1, 2)), li); li = ();
printf("%y %y\n", lid2((1, 3)), li); li = ();
printf("%y %y\n", lwrap((1, 4)), li); li = ();
printf("%y %y\n", lwrap2((1, 5)), li); li = ();
printf("%y %y\n", f4((1, 6)), li); li = ();
printf("%y %y\n", f5((1, 7)), li); li = ();
printf("%y %y\n", hid({"a": 1}), hi); hi = {};
printf("%y %y\n", hid2({"a": 2}), hi); hi = {};
printf("%y %y\n", sid("a"), sseen);
printf("%y %y\n", sid2("b"), sseen);
printf("%y %y\n", swrap("c"), sseen);
printf("%y %y\n", swrap2("d"), sseen);
printf("%y %y\n", f6("e"), sseen);
printf("%y %y\n", osid("f"), os);
printf("%y %y\n", did(2020-01-01Z), dt);
Ctor c1(8);
printf("%y\n", oid(c1) == ob);
int sub g1() { return c2.getN(); }
Ctor c2(9);
printf("%d %d\n", c2.getN(), seen);
printf("%d\n", g1());
# the cases with g1() and with Mut have the same result without the change of qore#10060: they guard it
class Mut {
    private { int n; float f; }
    constructor(int x, float y = 1.5) { n = x; f = y; }
    int getN() { return n; }
    float getF() { return f; }
    setN(int x) { n = x; }
    setF(float x) { f = x; }
}
Mut m(3);
sub change() { m.setN(77); m.setF(7.5); }
sub replace_m() { m = new Mut(5, 5.5); }
printf("%d %f\n", m.getN(), m.getF());
change();
printf("%d %f\n", m.getN(), m.getF());
replace_m();
printf("%d %f\n", m.getN(), m.getF());
for (int i = 0; i < 3; ++i) {
    Mut x(i);
    printf("%d\n", x.getN());
}

# an object that a function stores in a top-level variable is seen and changed by the functions that it calls
final class Fin {
    private { int n; float f; }
    constructor(int x, float y = 1.5) { n = x; f = y; }
    int getN() { return n; }
    float getF() { return f; }
    set(int x, float y) { n = x; f = y; }
}
class Open {
    private { int n; }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
Fin fin(1);
Open op(1);
sub change_fin() { fin.set(77, 7.5); }
sub replace_fin() { fin = new Fin(88, 8.5); }
sub change_op() { op.setN(77); }
int sub p1(int x) { fin = new Fin(x); change_fin(); return fin.getN(); }
int sub p2(int x) { fin = new Fin(x); replace_fin(); return fin.getN(); }
float sub p3(int x, float y) { fin = new Fin(x, y); change_fin(); return fin.getF(); }
int sub p4(int x) { op = new Open(x); change_op(); return op.getN(); }
int sub p5(int x) {
    int sum = 0;
    for (int i = 0; i < x; ++i) {
        fin = new Fin(i);
        if (i % 2) { change_fin(); }
        sum += fin.getN();
    }
    return sum;
}
int sub p6(int x) { fin = new Fin(x); return fin.getN(); }
int sub p7(int x) { Fin own(x); change_fin(); return own.getN(); }
printf("%d %d\n", p1(3), fin.getN());
printf("%d %d\n", p2(3), fin.getN());
printf("%f %f\n", p3(3, 2.5), fin.getF());
printf("%d %d\n", p4(3), op.getN());
printf("%d %d\n", p5(6), fin.getN());
printf("%d %d\n", p6(4), fin.getN());
printf("%d %d\n", p7(5), fin.getN());
printf("%y\n", (map p1($1), (1, 2)));

# an object that the constructor of a parent class, or the initializer of a member, gives to other code
object published;
class Publisher {
    constructor() { published = self; }
}
class Child inherits Publisher {
    private { int n; }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
int sub publish(object o) { published = o; return 1; }
class Initializer {
    private { int n; int z = publish(self); }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
class InitializerChild inherits Initializer {
    private { int k; }
    constructor(int x) : Initializer(1) { k = x; }
    final int getK() { return k; }
    final setK(int x) { k = x; }
}
# the parent class has only an initializer
class PlainParent {
    private { int p = 5; int q = publish(self); }
}
class PlainChild inherits PlainParent {
    private { int n; }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
# the constructor that gives the object to other code is that of a parent's parent, also on two paths
class Middle inherits Publisher {}
class OtherMiddle inherits Publisher {}
class Deep inherits Middle {
    private { int n; }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
class Diamond inherits Middle, OtherMiddle {
    private { int n; }
    constructor(int x) { n = x; }
    final int getN() { return n; }
    final setN(int x) { n = x; }
}
sub change_published() { published.setN(77); }
sub delete_published() { delete published; }
int sub q1(int x) { Child o(x); change_published(); return o.getN(); }
int sub q2(int x) { Initializer o(x); change_published(); return o.getN(); }
int sub q3(int x) { InitializerChild o(x); published.setK(78); return o.getK(); }
int sub q4(int x) { PlainChild o(x); change_published(); return o.getN(); }
int sub q5(int x) { Child o(x); delete_published(); return o.getN(); }
int sub q6(int x) { Deep o(x); change_published(); return o.getN(); }
int sub q7(int x) { Diamond o(x); change_published(); return o.getN(); }
printf("%d %d %d %d %d %d\n", q1(3), q2(4), q3(5), q4(6), q6(8), q7(9));
try {
    printf("%d\n", q5(7));
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}

# as "sident", with the stored parameter returned through the call of another function
string sub same(string x) { return x; }
string sub store_and_forward(string x) { sseen = x; return same(x); }
printf("%s %s\n", store_and_forward("fw"), sseen);
