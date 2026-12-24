#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9861: assignments of the elements of local lists whose type has a type parameter, in generic functions and in methods
# and static methods of a generic class. A row prints the list, with its type, or what is read from it, or the exception;
# its name gives the type argument, the declaration, the assignment and what is done with the list. See
# generic-list-element.qtest.
%modern
%disable-all-warnings
hashdecl Rec { int a = 0; }
class Cls { public { int n; } constructor(int x) { n = x; } }
class Sub inherits Cls { constructor(int x) : Cls(x) { } }
string sub show(auto v) {
    if (v.typeCode() == NT_LIST) { return "[" + ((foldl $1 + ", " + $2, (map show($1), v)) ?? "") + "]"; }
    if (v.typeCode() == NT_OBJECT) { return v.className() + " " + v.n; }
    return sprintf("%s %y", v.type(), v);
}
sub run(string n, code c, auto a, auto b, auto w) {
    string first;
    for (int i = 0; i < 3; ++i) {
        string t;
        try { t = show(c(a, b, w)); } catch (hash<ExceptionInfo> ex) { t = ex.err + ": " + ex.desc; }
        if (!i) { first = t; } else if (t != first) { first += " THEN " + t; }
    }
    printf("%s: %s\n", n, first);
}
auto sub f1<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; r += (l, l.fullType()); return r; }
auto sub f2<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f5<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f9<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f13<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; int i = 0; l[i] = a; l[i + 1] = b; r += (l, l.fullType()); return r; }
auto sub f15<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; int i = 0; l[i] = a; l[i + 1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f19<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; auto x = (l[0] = a); r += x; r += (l, l.fullType()); return r; }
auto sub f20<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; auto x = (l[0] = a); r += x; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f26<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[2] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f27<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[2] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f31<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = w; r += (l, l.fullType()); return r; }
auto sub f33<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = w; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f37<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = w; r += (l, l.fullType()); return r; }
auto sub f38<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f45<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[0] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f49<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; r += (l, l.fullType()); return r; }
auto sub f51<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f52<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; foreach T e in (l) { r += e; } return r; }
auto sub f55<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } r += (l, l.fullType()); return r; }
auto sub f56<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f59<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } code c = auto sub () { return l; }; r += c(); return r; }
auto sub f62<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f63<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f67<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[-1] = a; r += (l, l.fullType()); return r; }
auto sub f69<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[-1] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f73<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; push l, b; r += (l, l.fullType()); return r; }
auto sub f74<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; push l, b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f81<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f83<T>(T a, T b, auto w) { list<auto> r = (); list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f87<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f91<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[1] = b; r += (l, l.fullType()); return r; }
auto sub f98<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); int i = 0; l[i] = a; l[i + 1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f105<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); auto x = (l[0] = a); r += x; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f107<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); auto x = (l[0] = a); r += x; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f119<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = w; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f130<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[0] = b; foreach T e in (l) { r += e; } return r; }
auto sub f137<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[1] = b; l[0] = l[1]; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f142<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); for (int i = 0; i < 3; ++i) { l[i] = a; } foreach T e in (l) { r += e; } return r; }
auto sub f149<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); if (r.size() == 0) { l[0] = a; } else { l[1] = b; } code c = auto sub () { return l; }; r += c(); return r; }
auto sub f151<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[-1] = a; r += (l, l.fullType()); return r; }
auto sub f158<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; push l, b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f160<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; push l, b; foreach T e in (l) { r += e; } return r; }
auto sub f167<T>(T a, T b, auto w) { list<auto> r = (); list<T> l = (); try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f169<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; r += (l, l.fullType()); return r; }
auto sub f171<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f175<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; r += (l, l.fullType()); return r; }
auto sub f177<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f181<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; int i = 0; l[i] = a; l[i + 1] = b; r += (l, l.fullType()); return r; }
auto sub f183<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; int i = 0; l[i] = a; l[i + 1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f187<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; auto x = (l[0] = a); r += x; r += (l, l.fullType()); return r; }
auto sub f189<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; auto x = (l[0] = a); r += x; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f193<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[2] = a; r += (l, l.fullType()); return r; }
auto sub f195<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[2] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f199<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = w; r += (l, l.fullType()); return r; }
auto sub f201<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = w; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f205<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = w; r += (l, l.fullType()); return r; }
auto sub f207<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = w; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f208<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = w; foreach T e in (l) { r += e; } return r; }
auto sub f211<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[0] = b; r += (l, l.fullType()); return r; }
auto sub f213<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[0] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f214<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[0] = b; foreach T e in (l) { r += e; } return r; }
auto sub f217<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; r += (l, l.fullType()); return r; }
auto sub f219<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f223<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } r += (l, l.fullType()); return r; }
auto sub f225<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f229<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } r += (l, l.fullType()); return r; }
auto sub f231<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f234<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } l = NOTHING; l[0] = b; r += l; return r; }
auto sub f235<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[-1] = a; r += (l, l.fullType()); return r; }
auto sub f237<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[-1] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f241<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; push l, b; r += (l, l.fullType()); return r; }
auto sub f243<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; push l, b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f247<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; r += (l, l.fullType()); return r; }
auto sub f249<T>(T a, T b, auto w) { list<auto> r = (); *list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f254<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f261<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f263<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = b; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f275<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; auto x = (l[0] = a); r += x; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f277<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[2] = a; r += (l, l.fullType()); return r; }
auto sub f286<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = w; foreach T e in (l) { r += e; } return r; }
auto sub f293<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = w; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f295<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[0] = b; r += (l, l.fullType()); return r; }
auto sub f302<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = b; l[0] = l[1]; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f307<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } r += (l, l.fullType()); return r; }
auto sub f314<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f316<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } foreach T e in (l) { r += e; } return r; }
auto sub f325<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; push l, b; r += (l, l.fullType()); return r; }
auto sub f332<T>(T a, T b, auto w) { list<auto> r = (); list<*T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f337<T>(T a, T b, auto w) { list<auto> r = (); list<list<T>> n; list<T> l; n[0][0] = a; r += (n, n[0].fullType()); return r; }
auto sub f355<T>(T a, T b, auto w) { list<auto> r = (); list<list<T>> n; list<T> l; auto x = (n[0][0] = a); r += x; r += (n, n[0].fullType()); return r; }
auto sub f385<T>(T a, T b, auto w) { list<auto> r = (); list<list<T>> n; list<T> l; n[0][0] = a; n[0][1] = b; n[0][0] = n[0][1]; r += (n, n[0].fullType()); return r; }
auto sub f403<T>(T a, T b, auto w) { list<auto> r = (); list<list<T>> n; list<T> l; n[0][-1] = a; r += (n, n[0].fullType()); return r; }
auto sub f433<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; int i = 0; l[i] = a; l[i + 1] = b; r += (l, l.fullType()); return r; }
auto sub f442<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; auto x = (l[0] = a); r += x; foreach T e in (l) { r += e; } return r; }
auto sub f449<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[2] = a; code c = auto sub () { return l; }; r += c(); return r; }
auto sub f451<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = w; r += (l, l.fullType()); return r; }
auto sub f463<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[0] = b; r += (l, l.fullType()); return r; }
auto sub f465<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[0] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f479<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; for (int i = 0; i < 3; ++i) { l[i] = a; } code c = auto sub () { return l; }; r += c(); return r; }
auto sub f483<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f488<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[-1] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
auto sub f495<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; push l, b; list<T> c = l; c[0] = b; r += (l, c); return r; }
auto sub f497<T>(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; push l, b; code c = auto sub () { return l; }; r += c(); return r; }
class G<T> {
    auto m3(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
    static auto s4(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; foreach T e in (l) { r += e; } return r; }
    auto m7(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; r += (l, l.fullType()); return r; }
    static auto s8(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m14(T a, T b, auto w) { list<auto> r = (); list<T> l; int i = 0; l[i] = a; l[i + 1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m21(T a, T b, auto w) { list<auto> r = (); list<T> l; auto x = (l[0] = a); r += x; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m25(T a, T b, auto w) { list<auto> r = (); list<T> l; l[2] = a; r += (l, l.fullType()); return r; }
    auto m28(T a, T b, auto w) { list<auto> r = (); list<T> l; l[2] = a; foreach T e in (l) { r += e; } return r; }
    auto m31(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = w; r += (l, l.fullType()); return r; }
    auto m32(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m35(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = w; code c = auto sub () { return l; }; r += c(); return r; }
    auto m39(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = w; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m43(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[0] = b; r += (l, l.fullType()); return r; }
    static auto s44(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[0] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m50(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m57(T a, T b, auto w) { list<auto> r = (); list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m61(T a, T b, auto w) { list<auto> r = (); list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } r += (l, l.fullType()); return r; }
    auto m68(T a, T b, auto w) { list<auto> r = (); list<T> l; l[-1] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m75(T a, T b, auto w) { list<auto> r = (); list<T> l; l[0] = a; push l, b; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m79(T a, T b, auto w) { list<auto> r = (); list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; r += (l, l.fullType()); return r; }
    static auto s80(T a, T b, auto w) { list<auto> r = (); list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m82(T a, T b, auto w) { list<auto> r = (); list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; foreach T e in (l) { r += e; } return r; }
    auto m89(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; code c = auto sub () { return l; }; r += c(); return r; }
    auto m103(T a, T b, auto w) { list<auto> r = (); list<T> l = (); auto x = (l[0] = a); r += x; r += (l, l.fullType()); return r; }
    auto m110(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[2] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    static auto s112(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[2] = a; foreach T e in (l) { r += e; } return r; }
    auto m121(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[1] = w; r += (l, l.fullType()); return r; }
    static auto s128(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[0] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m135(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[0] = a; l[1] = b; l[0] = l[1]; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m146(T a, T b, auto w) { list<auto> r = (); list<T> l = (); if (r.size() == 0) { l[0] = a; } else { l[1] = b; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m153(T a, T b, auto w) { list<auto> r = (); list<T> l = (); l[-1] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m165(T a, T b, auto w) { list<auto> r = (); list<T> l = (); try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m170(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m176(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m182(T a, T b, auto w) { list<auto> r = (); *list<T> l; int i = 0; l[i] = a; l[i + 1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m188(T a, T b, auto w) { list<auto> r = (); *list<T> l; auto x = (l[0] = a); r += x; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m194(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[2] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m200(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m206(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m212(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[0] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m218(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; l[1] = b; l[0] = l[1]; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m224(T a, T b, auto w) { list<auto> r = (); *list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m227(T a, T b, auto w) { list<auto> r = (); *list<T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } code c = auto sub () { return l; }; r += c(); return r; }
    auto m230(T a, T b, auto w) { list<auto> r = (); *list<T> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m236(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[-1] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m242(T a, T b, auto w) { list<auto> r = (); *list<T> l; l[0] = a; push l, b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m248(T a, T b, auto w) { list<auto> r = (); *list<T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m259(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = b; r += (l, l.fullType()); return r; }
    auto m268(T a, T b, auto w) { list<auto> r = (); list<*T> l; int i = 0; l[i] = a; l[i + 1] = b; foreach T e in (l) { r += e; } return r; }
    auto m279(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[2] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m284(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    static auto s284(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m291(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = w; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m298(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[0] = b; foreach T e in (l) { r += e; } return r; }
    auto m302(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[0] = a; l[1] = b; l[0] = l[1]; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m309(T a, T b, auto w) { list<auto> r = (); list<*T> l; for (int i = 0; i < 3; ++i) { l[i] = a; } list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m323(T a, T b, auto w) { list<auto> r = (); list<*T> l; l[-1] = a; code c = auto sub () { return l; }; r += c(); return r; }
    auto m334(T a, T b, auto w) { list<auto> r = (); list<*T> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; foreach T e in (l) { r += e; } return r; }
    auto m373(T a, T b, auto w) { list<auto> r = (); list<list<T>> n; list<T> l; n[0][0] = a; n[0][1] = w; r += (n, n[0].fullType()); return r; }
    auto m424(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; foreach T e in (l) { r += e; } return r; }
    static auto s428(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[1] = b; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m435(T a, T b, auto w) { list<auto> r = (); list<auto> l; int i = 0; l[i] = a; l[i + 1] = b; list<T> c = l; c[0] = b; r += (l, c); return r; }
    static auto s440(T a, T b, auto w) { list<auto> r = (); list<auto> l; auto x = (l[0] = a); r += x; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m447(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[2] = a; list<T> c = l; c[0] = b; r += (l, c); return r; }
    auto m458(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[1] = w; auto y = l[0]; r += y; T z = l[0]; r += z; return r; }
    auto m467(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[0] = b; code c = auto sub () { return l; }; r += c(); return r; }
    static auto s472(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[0] = a; l[1] = b; l[0] = l[1]; foreach T e in (l) { r += e; } return r; }
    auto m481(T a, T b, auto w) { list<auto> r = (); list<auto> l; if (r.size() == 0) { l[0] = a; } else { l[1] = b; } r += (l, l.fullType()); return r; }
    auto m490(T a, T b, auto w) { list<auto> r = (); list<auto> l; l[-1] = a; foreach T e in (l) { r += e; } return r; }
    auto m502(T a, T b, auto w) { list<auto> r = (); list<auto> l; try { l[0] = w; } catch (hash<ExceptionInfo> ex) { r += ex.desc; } l[0] = a; foreach T e in (l) { r += e; } return r; }
}

run("int, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, first, read", auto sub (auto a, auto b, auto w) { return f2<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, first, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m3(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, two, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m7(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, two, read", auto sub (auto a, auto b, auto w) { return G<int>::s8(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, two, copy", auto sub (auto a, auto b, auto w) { return f9<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, index, return", auto sub (auto a, auto b, auto w) { return f13<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, index, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m14(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, index, copy", auto sub (auto a, auto b, auto w) { return f15<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, result, return", auto sub (auto a, auto b, auto w) { return f19<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, result, read", auto sub (auto a, auto b, auto w) { return f20<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, result, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m21(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, gap, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m25(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, gap, read", auto sub (auto a, auto b, auto w) { return f26<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, gap, copy", auto sub (auto a, auto b, auto w) { return f27<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong, return", auto sub (auto a, auto b, auto w) { return f31<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m32(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong, copy", auto sub (auto a, auto b, auto w) { return f33<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong second, return", auto sub (auto a, auto b, auto w) { return f37<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong second, read", auto sub (auto a, auto b, auto w) { return f38<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, wrong second, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m39(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, again, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m43(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, again, read", auto sub (auto a, auto b, auto w) { return G<int>::s44(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, again, copy", auto sub (auto a, auto b, auto w) { return f45<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, swap, return", auto sub (auto a, auto b, auto w) { return f49<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, swap, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m50(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, swap, copy", auto sub (auto a, auto b, auto w) { return f51<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, loop, return", auto sub (auto a, auto b, auto w) { return f55<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, loop, read", auto sub (auto a, auto b, auto w) { return f56<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, loop, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m57(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, branch, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m61(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, branch, read", auto sub (auto a, auto b, auto w) { return f62<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, branch, copy", auto sub (auto a, auto b, auto w) { return f63<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, negative, return", auto sub (auto a, auto b, auto w) { return f67<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, negative, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m68(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, negative, copy", auto sub (auto a, auto b, auto w) { return f69<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, push after, return", auto sub (auto a, auto b, auto w) { return f73<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, push after, read", auto sub (auto a, auto b, auto w) { return f74<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, push after, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m75(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, caught, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m79(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, caught, read", auto sub (auto a, auto b, auto w) { return G<int>::s80(a, b, w); }, 7, 1766550000000000, "text");
run("int, no value, caught, copy", auto sub (auto a, auto b, auto w) { return f81<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, first, copy", auto sub (auto a, auto b, auto w) { return f87<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, first, closure", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m89(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, index, read", auto sub (auto a, auto b, auto w) { return f98<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, result, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m103(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, result, copy", auto sub (auto a, auto b, auto w) { return f105<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, result, closure", auto sub (auto a, auto b, auto w) { return f107<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, gap, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m110(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, gap, each", auto sub (auto a, auto b, auto w) { return G<int>::s112(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, wrong, closure", auto sub (auto a, auto b, auto w) { return f119<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m121(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, again, read", auto sub (auto a, auto b, auto w) { return G<int>::s128(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, again, each", auto sub (auto a, auto b, auto w) { return f130<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, swap, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m135(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, swap, closure", auto sub (auto a, auto b, auto w) { return f137<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, loop, each", auto sub (auto a, auto b, auto w) { return f142<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, branch, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m146(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, branch, closure", auto sub (auto a, auto b, auto w) { return f149<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, negative, return", auto sub (auto a, auto b, auto w) { return f151<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, negative, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m153(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, push after, read", auto sub (auto a, auto b, auto w) { return f158<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, push after, each", auto sub (auto a, auto b, auto w) { return f160<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, caught, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m165(a, b, w); }, 7, 1766550000000000, "text");
run("int, empty, caught, closure", auto sub (auto a, auto b, auto w) { return f167<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, first, return", auto sub (auto a, auto b, auto w) { return f169<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, first, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m170(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, first, copy", auto sub (auto a, auto b, auto w) { return f171<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, two, return", auto sub (auto a, auto b, auto w) { return f175<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, two, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m176(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, two, copy", auto sub (auto a, auto b, auto w) { return f177<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, index, return", auto sub (auto a, auto b, auto w) { return f181<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, index, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m182(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, index, copy", auto sub (auto a, auto b, auto w) { return f183<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, result, return", auto sub (auto a, auto b, auto w) { return f187<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, result, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m188(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, result, copy", auto sub (auto a, auto b, auto w) { return f189<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, gap, return", auto sub (auto a, auto b, auto w) { return f193<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, gap, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m194(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, gap, copy", auto sub (auto a, auto b, auto w) { return f195<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong, return", auto sub (auto a, auto b, auto w) { return f199<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m200(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong, copy", auto sub (auto a, auto b, auto w) { return f201<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong second, return", auto sub (auto a, auto b, auto w) { return f205<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong second, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m206(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, wrong second, copy", auto sub (auto a, auto b, auto w) { return f207<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, again, return", auto sub (auto a, auto b, auto w) { return f211<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, again, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m212(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, again, copy", auto sub (auto a, auto b, auto w) { return f213<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, swap, return", auto sub (auto a, auto b, auto w) { return f217<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, swap, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m218(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, swap, copy", auto sub (auto a, auto b, auto w) { return f219<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, loop, return", auto sub (auto a, auto b, auto w) { return f223<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, loop, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m224(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, loop, copy", auto sub (auto a, auto b, auto w) { return f225<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, branch, return", auto sub (auto a, auto b, auto w) { return f229<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, branch, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m230(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, branch, copy", auto sub (auto a, auto b, auto w) { return f231<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, negative, return", auto sub (auto a, auto b, auto w) { return f235<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, negative, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m236(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, negative, copy", auto sub (auto a, auto b, auto w) { return f237<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, push after, return", auto sub (auto a, auto b, auto w) { return f241<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, push after, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m242(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, push after, copy", auto sub (auto a, auto b, auto w) { return f243<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, caught, return", auto sub (auto a, auto b, auto w) { return f247<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, caught, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m248(a, b, w); }, 7, 1766550000000000, "text");
run("int, or nothing, caught, copy", auto sub (auto a, auto b, auto w) { return f249<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, first, read", auto sub (auto a, auto b, auto w) { return f254<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, two, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m259(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, two, copy", auto sub (auto a, auto b, auto w) { return f261<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, two, closure", auto sub (auto a, auto b, auto w) { return f263<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, index, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m268(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, result, closure", auto sub (auto a, auto b, auto w) { return f275<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, gap, return", auto sub (auto a, auto b, auto w) { return f277<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, gap, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m279(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, wrong, read", auto sub (auto a, auto b, auto w) { return G<int>::s284(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, wrong, each", auto sub (auto a, auto b, auto w) { return f286<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, wrong second, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m291(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, wrong second, closure", auto sub (auto a, auto b, auto w) { return f293<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, again, return", auto sub (auto a, auto b, auto w) { return f295<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, again, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m298(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, swap, read", auto sub (auto a, auto b, auto w) { return f302<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, loop, return", auto sub (auto a, auto b, auto w) { return f307<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, loop, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m309(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, branch, read", auto sub (auto a, auto b, auto w) { return f314<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, branch, each", auto sub (auto a, auto b, auto w) { return f316<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, negative, closure", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m323(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, push after, return", auto sub (auto a, auto b, auto w) { return f325<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, caught, read", auto sub (auto a, auto b, auto w) { return f332<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, of or nothing, caught, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m334(a, b, w); }, 7, 1766550000000000, "text");
run("int, nested, first, return", auto sub (auto a, auto b, auto w) { return f337<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, nested, result, return", auto sub (auto a, auto b, auto w) { return f355<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, nested, wrong second, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m373(a, b, w); }, 7, 1766550000000000, "text");
run("int, nested, swap, return", auto sub (auto a, auto b, auto w) { return f385<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, nested, negative, return", auto sub (auto a, auto b, auto w) { return f403<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, first, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m424(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, two, read", auto sub (auto a, auto b, auto w) { return G<int>::s428(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, index, return", auto sub (auto a, auto b, auto w) { return f433<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, index, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m435(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, result, read", auto sub (auto a, auto b, auto w) { return G<int>::s440(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, result, each", auto sub (auto a, auto b, auto w) { return f442<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, gap, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m447(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, gap, closure", auto sub (auto a, auto b, auto w) { return f449<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, wrong, return", auto sub (auto a, auto b, auto w) { return f451<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, wrong second, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m458(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, again, return", auto sub (auto a, auto b, auto w) { return f463<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, again, copy", auto sub (auto a, auto b, auto w) { return f465<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, again, closure", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m467(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, swap, each", auto sub (auto a, auto b, auto w) { return G<int>::s472(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, loop, closure", auto sub (auto a, auto b, auto w) { return f479<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, branch, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m481(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, branch, copy", auto sub (auto a, auto b, auto w) { return f483<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, negative, read", auto sub (auto a, auto b, auto w) { return f488<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, negative, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m490(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, push after, copy", auto sub (auto a, auto b, auto w) { return f495<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, push after, closure", auto sub (auto a, auto b, auto w) { return f497<int>(a, b, w); }, 7, 1766550000000000, "text");
run("int, auto, caught, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m502(a, b, w); }, 7, 1766550000000000, "text");
run("int large, no value, first, each", auto sub (auto a, auto b, auto w) { return G<int>::s4(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, first, closure", auto sub (auto a, auto b, auto w) { return f5<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, index, return", auto sub (auto a, auto b, auto w) { return f13<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, result, read", auto sub (auto a, auto b, auto w) { return f20<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, result, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m21(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, gap, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m28(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, wrong, closure", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m35(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, wrong second, return", auto sub (auto a, auto b, auto w) { return f37<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, again, read", auto sub (auto a, auto b, auto w) { return G<int>::s44(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, swap, copy", auto sub (auto a, auto b, auto w) { return f51<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, swap, each", auto sub (auto a, auto b, auto w) { return f52<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, loop, closure", auto sub (auto a, auto b, auto w) { return f59<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, negative, return", auto sub (auto a, auto b, auto w) { return f67<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, negative, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m68(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, push after, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m75(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, caught, each", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m82(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, no value, caught, closure", auto sub (auto a, auto b, auto w) { return f83<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, result, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m103(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, result, copy", auto sub (auto a, auto b, auto w) { return f105<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, again, read", auto sub (auto a, auto b, auto w) { return G<int>::s128(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, again, each", auto sub (auto a, auto b, auto w) { return f130<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, branch, closure", auto sub (auto a, auto b, auto w) { return f149<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, empty, negative, return", auto sub (auto a, auto b, auto w) { return f151<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, two, return", auto sub (auto a, auto b, auto w) { return f175<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, two, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m176(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, index, read", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m182(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, gap, copy", auto sub (auto a, auto b, auto w) { return f195<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, wrong, copy", auto sub (auto a, auto b, auto w) { return f201<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, wrong second, each", auto sub (auto a, auto b, auto w) { return f208<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, again, each", auto sub (auto a, auto b, auto w) { return f214<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, loop, closure", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m227(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, branch, lost", auto sub (auto a, auto b, auto w) { return f234<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, or nothing, push after, return", auto sub (auto a, auto b, auto w) { return f241<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, of or nothing, first, read", auto sub (auto a, auto b, auto w) { return f254<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, of or nothing, two, return", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m259(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, of or nothing, gap, copy", auto sub (auto a, auto b, auto w) { G<int> g(); return g.m279(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, of or nothing, swap, read", auto sub (auto a, auto b, auto w) { return f302<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, of or nothing, push after, return", auto sub (auto a, auto b, auto w) { return f325<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, nested, swap, return", auto sub (auto a, auto b, auto w) { return f385<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("int large, nested, negative, return", auto sub (auto a, auto b, auto w) { return f403<int>(a, b, w); }, 1766550000000000, -1766550000000001, 1.5);
run("string, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<string>(a, b, w); }, "a", "a text that needs a node", 3);
run("string, no value, wrong, return", auto sub (auto a, auto b, auto w) { return f31<string>(a, b, w); }, "a", "a text that needs a node", 3);
run("string, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<string>(a, b, w); }, "a", "a text that needs a node", 3);
run("string, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<string> g(); return g.m121(a, b, w); }, "a", "a text that needs a node", 3);
run("float, no value, first, read", auto sub (auto a, auto b, auto w) { return f2<float>(a, b, w); }, 1.5, -0.0, "text");
run("float, no value, caught, read", auto sub (auto a, auto b, auto w) { return G<float>::s80(a, b, w); }, 1.5, -0.0, "text");
run("float, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<float>(a, b, w); }, 1.5, -0.0, "text");
run("float, auto, wrong second, read", auto sub (auto a, auto b, auto w) { G<float> g(); return g.m458(a, b, w); }, 1.5, -0.0, "text");
run("bool, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<bool>(a, b, w); }, True, False, "text");
run("bool, no value, wrong, read", auto sub (auto a, auto b, auto w) { G<bool> g(); return g.m32(a, b, w); }, True, False, "text");
run("bool, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<bool>(a, b, w); }, True, False, "text");
run("bool, auto, wrong, return", auto sub (auto a, auto b, auto w) { return f451<bool>(a, b, w); }, True, False, "text");
run("number, no value, two, return", auto sub (auto a, auto b, auto w) { G<number> g(); return g.m7(a, b, w); }, 1.5n, 1766550000000000n, "text");
run("number, no value, wrong, return", auto sub (auto a, auto b, auto w) { return f31<number>(a, b, w); }, 1.5n, 1766550000000000n, "text");
run("number, empty, gap, read", auto sub (auto a, auto b, auto w) { G<number> g(); return g.m110(a, b, w); }, 1.5n, 1766550000000000n, "text");
run("number, of or nothing, wrong, read", auto sub (auto a, auto b, auto w) { return G<number>::s284(a, b, w); }, 1.5n, 1766550000000000n, "text");
run("Cls, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, no value, first, read", auto sub (auto a, auto b, auto w) { return f2<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, no value, wrong, return", auto sub (auto a, auto b, auto w) { return f31<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, no value, wrong, read", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m32(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, empty, index, read", auto sub (auto a, auto b, auto w) { return f98<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m121(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, or nothing, first, return", auto sub (auto a, auto b, auto w) { return f169<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, or nothing, first, read", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m170(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, or nothing, wrong, return", auto sub (auto a, auto b, auto w) { return f199<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, or nothing, wrong, read", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m200(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, of or nothing, first, read", auto sub (auto a, auto b, auto w) { return f254<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, of or nothing, two, return", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m259(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, of or nothing, wrong, read", auto sub (auto a, auto b, auto w) { return G<Cls>::s284(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, of or nothing, caught, read", auto sub (auto a, auto b, auto w) { return f332<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, nested, first, return", auto sub (auto a, auto b, auto w) { return f337<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, nested, result, return", auto sub (auto a, auto b, auto w) { return f355<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, nested, wrong second, return", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m373(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, auto, two, read", auto sub (auto a, auto b, auto w) { return G<Cls>::s428(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, auto, index, return", auto sub (auto a, auto b, auto w) { return f433<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, auto, wrong, return", auto sub (auto a, auto b, auto w) { return f451<Cls>(a, b, w); }, new Cls(1), new Sub(2), 3);
run("Cls, auto, wrong second, read", auto sub (auto a, auto b, auto w) { G<Cls> g(); return g.m458(a, b, w); }, new Cls(1), new Sub(2), 3);
run("*int, no value, index, return", auto sub (auto a, auto b, auto w) { return f13<*int>(a, b, w); }, 7, NOTHING, "text");
run("*int, empty, result, return", auto sub (auto a, auto b, auto w) { G<*int> g(); return g.m103(a, b, w); }, 7, NOTHING, "text");
run("*int, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<*int> g(); return g.m121(a, b, w); }, 7, NOTHING, "text");
run("*int, or nothing, caught, return", auto sub (auto a, auto b, auto w) { return f247<*int>(a, b, w); }, 7, NOTHING, "text");
run("list<int>, no value, result, return", auto sub (auto a, auto b, auto w) { return f19<list<int>>(a, b, w); }, (1, 2), (1766550000000000,), "text");
run("list<int>, no value, caught, read", auto sub (auto a, auto b, auto w) { return G<list<int>>::s80(a, b, w); }, (1, 2), (1766550000000000,), "text");
run("list<int>, empty, index, read", auto sub (auto a, auto b, auto w) { return f98<list<int>>(a, b, w); }, (1, 2), (1766550000000000,), "text");
run("list<int>, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<list<int>> g(); return g.m121(a, b, w); }, (1, 2), (1766550000000000,), "text");
run("hash<string, int>, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<hash<string, int>>(a, b, w); }, {"a": 1}, {"a": 1766550000000000}, 3);
run("hash<string, int>, no value, wrong, read", auto sub (auto a, auto b, auto w) { G<hash<string, int>> g(); return g.m32(a, b, w); }, {"a": 1}, {"a": 1766550000000000}, 3);
run("hash<string, int>, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<hash<string, int>>(a, b, w); }, {"a": 1}, {"a": 1766550000000000}, 3);
run("hash<string, int>, auto, wrong, return", auto sub (auto a, auto b, auto w) { return f451<hash<string, int>>(a, b, w); }, {"a": 1}, {"a": 1766550000000000}, 3);
run("union<int, string>, no value, first, return", auto sub (auto a, auto b, auto w) { return f1<union<int, string>>(a, b, w); }, 7, "b", 1.5);
run("union<int, string>, no value, wrong, return", auto sub (auto a, auto b, auto w) { return f31<union<int, string>>(a, b, w); }, 7, "b", 1.5);
run("union<int, string>, empty, gap, read", auto sub (auto a, auto b, auto w) { G<union<int, string>> g(); return g.m110(a, b, w); }, 7, "b", 1.5);
run("union<int, string>, auto, wrong, return", auto sub (auto a, auto b, auto w) { return f451<union<int, string>>(a, b, w); }, 7, "b", 1.5);
run("auto, no value, two, return", auto sub (auto a, auto b, auto w) { G<auto> g(); return g.m7(a, b, w); }, 7, "c", 1.5);
run("auto, no value, wrong, return", auto sub (auto a, auto b, auto w) { G<auto> g(); return g.m31(a, b, w); }, 7, "c", 1.5);
run("auto, of or nothing, wrong, read", auto sub (auto a, auto b, auto w) { G<auto> g(); return g.m284(a, b, w); }, 7, "c", 1.5);
run("auto, of or nothing, swap, read", auto sub (auto a, auto b, auto w) { G<auto> g(); return g.m302(a, b, w); }, 7, "c", 1.5);
run("softint, no value, index, return", auto sub (auto a, auto b, auto w) { return f13<softint>(a, b, w); }, 7, "8", "9");
run("softint, no value, wrong second, return", auto sub (auto a, auto b, auto w) { return f37<softint>(a, b, w); }, 7, "8", "9");
run("softint, empty, again, read", auto sub (auto a, auto b, auto w) { return G<softint>::s128(a, b, w); }, 7, "8", "9");
run("date, no value, result, return", auto sub (auto a, auto b, auto w) { return f19<date>(a, b, w); }, 2026-01-01Z, 1D, "text");
run("date, empty, index, read", auto sub (auto a, auto b, auto w) { return f98<date>(a, b, w); }, 2026-01-01Z, 1D, "text");
run("date, empty, wrong second, return", auto sub (auto a, auto b, auto w) { G<date> g(); return g.m121(a, b, w); }, 2026-01-01Z, 1D, "text");
run("date, or nothing, wrong, read", auto sub (auto a, auto b, auto w) { G<date> g(); return g.m200(a, b, w); }, 2026-01-01Z, 1D, "text");
run("hash<Rec>, no value, first, read", auto sub (auto a, auto b, auto w) { return f2<hash<Rec>>(a, b, w); }, <Rec>{"a": 1}, <Rec>{"a": 1766550000000000}, 3);
run("hash<Rec>, no value, caught, read", auto sub (auto a, auto b, auto w) { return G<hash<Rec>>::s80(a, b, w); }, <Rec>{"a": 1}, <Rec>{"a": 1766550000000000}, 3);
run("hash<Rec>, empty, two, return", auto sub (auto a, auto b, auto w) { return f91<hash<Rec>>(a, b, w); }, <Rec>{"a": 1}, <Rec>{"a": 1766550000000000}, 3);
run("hash<Rec>, nested, wrong second, return", auto sub (auto a, auto b, auto w) { G<hash<Rec>> g(); return g.m373(a, b, w); }, <Rec>{"a": 1}, <Rec>{"a": 1766550000000000}, 3);
# a closure with a list of its own, called in another instantiation; recursion with another type argument; child classes
code sub mk_own<T>(T a) { return auto sub () { list<T> l; l[0] = a; return (l, l.fullType()); }; }
code sub mk_captured<T>(T a) { list<T> l; return auto sub () { l[0] = a; return (l, l.fullType()); }; }
auto sub in_other<T>(T a, code c) { list<T> l; l[0] = a; auto x = c(); list<T> m; m[0] = a; return (l.fullType(), x, m.fullType()); }
auto sub recurse<T>(T a, int n) { list<T> l; auto x = n ? recurse<list<T>>((a,), n - 1) : 0; l[0] = a; return (l, l.fullType(), x); }
auto sub other_type<T>(T a, int n) { list<T> l; auto x = n ? other_type<string>("s" + n, n - 1) : 0; l[0] = a; return (l, l.fullType(), x); }
class Parent<T> { auto first(auto x) { list<T> l; l[0] = x; return (l, l.fullType()); } static auto sfirst(auto x) { *list<T> l; l[0] = x; return (l, l.fullType()); } }
class IntChild inherits Parent<int> { auto own(int x) { return (first(x), sfirst(x)); } }
class ListChild<U> inherits Parent<list<U>> { auto own(U u) { list<U> l; l[0] = u; return (l.fullType(), first((u,)), l.fullType()); } }
run("int, closure, own list", auto sub (auto a, auto b, auto w) { code c = mk_own<int>(a); return c(); }, 7, 8, "text");
run("int, closure, in another instantiation", auto sub (auto a, auto b, auto w) { return in_other<string>(w, mk_own<int>(a)); }, 7, 8, "text");
run("int, closure, captured list", auto sub (auto a, auto b, auto w) { return in_other<string>(w, mk_captured<int>(a)); }, 7, 8, "text");
run("int, recursion, nested types", auto sub (auto a, auto b, auto w) { return recurse<int>(a, 3); }, 7, 8, "text");
run("int, recursion, another type", auto sub (auto a, auto b, auto w) { return other_type<int>(a, 2); }, 7, 8, "text");
run("int, child class, own", auto sub (auto a, auto b, auto w) { IntChild c(); return c.own(a); }, 7, 8, "text");
run("int, child class, wrong", auto sub (auto a, auto b, auto w) { IntChild c(); return c.first(w); }, 7, 8, "text");
run("int, child class, static", auto sub (auto a, auto b, auto w) { return IntChild::sfirst(a); }, 7, 8, "text");
run("int, child class, static wrong", auto sub (auto a, auto b, auto w) { return IntChild::sfirst(w); }, 7, 8, "text");
run("int, generic child class", auto sub (auto a, auto b, auto w) { ListChild<int> c(); return c.own(a); }, 7, 8, "text");
