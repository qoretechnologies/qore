# += on an untyped local that holds a list or hash changes it and keeps its type: only an operand that becomes the value
# of an any or auto! local loses its complex type (qore#9670)
%modern
%allow-weak-references

hashdecl P {
    int a = 1;
}

string sub show(auto v) {
    return sprintf("<%s>%y", v.fullType(), v);
}

# the value used and not used, on a list that an element assignment made
sub test_list() {
    auto! a;
    a[0] = 99;
    auto y = (a += 1);
    printf("list used: %s %s\n", show(a), show(y));
    auto! b;
    b[0] = 99;
    b += 1;
    b += (2, "x");
    printf("list: %s\n", show(b));
    any c;
    c[0] = 99;
    c += 1;
    y = (c += (2, 3));
    printf("any: %s %s\n", show(c), show(y));
    # another holder: the copy keeps the type, too
    auto! d;
    d[0] = 99;
    auto z = d;
    y = (d += 1);
    z += 2;
    printf("shared: %s %s %s\n", show(d), show(y), show(z));
    # the operand becomes the value
    auto! e;
    y = (e += (1, 2));
    e += "x";
    any f;
    f += (1, 2);
    f += "x";
    printf("operand: %s %s %s\n", show(e), show(y), show(f));
}

sub test_hash() {
    auto! a;
    a.x = 1;
    auto y = (a += {"y": 2});
    printf("hash used: %s %s\n", show(a), show(y));
    any b;
    b.x = 1;
    b += {"y": "s"};
    printf("hash: %s\n", show(b));
    auto! c;
    y = (c += <P>{});
    c += {"other": 1};
    any d;
    d += <P>{};
    d += {"other": 1};
    printf("operand: %s %s %s\n", show(c), show(y), show(d));
}

# an element of the list stays the one that a weak reference designates, with its type
sub test_element(bool used) {
    auto! a;
    a[0] = 99;
    auto y;
    if (used) {
        y = (a += (<P>{},));
    } else {
        a += (<P>{},);
    }
    auto w := a[1];
    if (used) {
        y = (a += 5);
    } else {
        a += 5;
    }
    try {
        w.a = 7;
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    printf("element: %s %s %s\n", show(a), show(w), show(y));
    try {
        a[1].other = 1;
        printf("stored: %y\n", a);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
}

for (int i = 0; i < 3; ++i) {
    test_list();
    test_hash();
    test_element(True);
    test_element(False);
}

# top-level locals
auto! t;
t[0] = 99;
auto u = (t += (<P>{},));
t += 1;
printf("top-level: %s %s\n", show(t), show(u));
any v;
v.x = 1;
v += {"p": <P>{}};
u = (v += {"y": 2});
printf("top-level: %s %s\n", show(v), show(u));
