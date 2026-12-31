%modern

# the reference elements of a hash are bound with no lock of the target held, also those of the members that its
# hashdecl inherits (qore#9670)

hashdecl Base {
    *reference<int> r;
}

hashdecl Child inherits Base {
    int a;
}

class Target {
    public {
        list<hash<Child>> l;
        int i = 1;
    }
}

Target t();
hash<auto> e = {"a": 1, "r": \t.i};
list<auto> v = (e,);
t.l = v;
t.l[0].r = 5;
printf("%d %y\n", t.i, exists t.l[0].r);
push t.l, <Child>{"a": 2, "r": \t.i};
t.l[1].r = 6;
printf("%d %d\n", t.i, t.l.size());
