# probes of map-source-variable-changed.qtest: the list of a loop over a variable that is also the target of a weak
# assignment in the code (which never runs) is let go when the operator or the foreach statement ends, also at a
# return, a break or an exception, and a loop that only reads the variable does not keep its list, so that a change
# of the variable afterwards changes the list that a weak reference designates, and the objects of a list that the
# statement replaces are destroyed when the AST interpreter destroys them; the program prints one line

%modern
%allow-weak-references

our list<auto> gl;
our hash<auto> gh;
our list<string> log = ();
our auto rec;
our bool never = False;

class D {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        log += "d" + n;
    }

    string n() {
        return n;
    }
}

class DX {
    destructor() {
        log += "dx";
        throw "DX";
    }
}

bool sub mark() {
    log += "m";
    return False;
}

hash<auto> sub stop(hash<auto> h) {
    if (h.a == 1) {
        throw "STOP";
    }
    return h;
}

list<hash<auto>> sub mkh() {
    return ({"a": 1}, {"a": 2});
}

# A: the objects of the list are destroyed when the variable is assigned, before mark() runs
string sub row_a() {
    log = ();
    list<D> l = (new D("1"), new D("2"));
    if (never) { l := gl; }
    string s = (map $1.n(), l).join("") + ((l = ()) ? "" : "") + (mark() ? "" : "");
    return s + ":" + log.join(",");
}

# B: a push after the operator in the same statement changes the list that w designates
string sub row_b() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    int n = (map $1, l).size() + elements (push l, {"a": 6});
    return sprintf("%d/%d", n, elements w);
}

string sub row_b_int() {
    list<int> l = (1, 2);
    if (never) { l := gl; }
    auto w;
    w := l;
    int n = (map $1, l).size() + elements (push l, 6);
    return sprintf("%d/%d", n, elements w);
}

# C: a foreach left by a return (two of them) or a break; the push follows in on_exit or after the loop
string sub row_c(int stop) {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    on_exit {
        push l, {"a": 6};
        rec = elements w;
    }
    foreach hash<auto> h in (l) {
        if (h.a == stop) {
            return "r1";
        }
        if (h.a == 2) {
            return "r2";
        }
    }
    return "end";
}

string sub row_c_break() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    foreach hash<auto> h in (l) {
        if (h.a == 1) {
            break;
        }
    }
    push l, {"a": 6};
    return sprintf("%d", elements w);
}

# D: the body raises and the catch block pushes; also with map
string sub row_d() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    try {
        foreach hash<auto> h in (l) {
            if (h.a == 1) {
                throw "STOP";
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        push l, {"a": 6};
    }
    return sprintf("%d", elements w);
}

string sub row_d_map() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    try {
        list<auto> r = map stop($1), l;
        delete r;
    } catch (hash<ExceptionInfo> ex) {
        push l, {"a": 6};
    }
    return sprintf("%d", elements w);
}

# E: the variable is read whole, then changed in the same statement
string sub row_e() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    int n = elements l + elements (push l, {"a": 6});
    return sprintf("%d/%d", n, elements w);
}

# F: the destructor of the list's object raises when the variable is removed
string sub row_f() {
    log = ();
    auto l = (new DX(),);
    if (never) { l := gl; }
    bool b;
    try {
        b = (l === (l = NOTHING)) || mark();
    } catch (hash<ExceptionInfo> ex) {
        log += ex.err;
    }
    return sprintf("%y:", b) + log.join(",");
}

# B for select, foldl and a hash map
string sub row_b_ops() {
    list<string> out = ();
    {
        list<hash<auto>> l = mkh();
        if (never) { l := gl; }
        auto w;
        w := l;
        int n = (select l, $1.a > 0).size() + elements (push l, {"a": 6});
        out += sprintf("%d/%d", n, elements w);
    }
    {
        list<int> l = (1, 2);
        if (never) { l := gl; }
        auto w;
        w := l;
        int n = (foldl $1 + $2, l) + elements (push l, 6);
        out += sprintf("%d/%d", n, elements w);
    }
    {
        list<hash<auto>> l = mkh();
        if (never) { l := gl; }
        auto w;
        w := l;
        int n = (map {string($1.a): True}, l).size() + elements (push l, {"a": 6});
        out += sprintf("%d/%d", n, elements w);
    }
    return out.join(" ");
}

# D with map over a list of ints
int sub istop(int v) {
    if (v == 1) {
        throw "STOP";
    }
    return v;
}

string sub row_d_int() {
    list<int> l = (1, 2);
    if (never) { l := gl; }
    auto w;
    w := l;
    try {
        list<int> r = map istop($1), l;
        delete r;
    } catch (hash<ExceptionInfo> ex) {
        push l, 6;
    }
    return sprintf("%d", elements w);
}

# G: the variable is read in a loop that does not change it, and changed after the loop
string sub row_g() {
    list<int> l = (1, 2);
    if (never) { l := gl; }
    auto w;
    w := l;
    int n;
    for (int i = 0; i < 3; ++i) {
        n = l.size();
    }
    push l, 6;
    return sprintf("%d/%d", n, elements w);
}

string sub row_g_hash() {
    list<hash<auto>> l = mkh();
    if (never) { l := gl; }
    auto w;
    w := l;
    int n;
    for (int i = 0; i < 3; ++i) {
        n = l.size();
    }
    push l, {"a": 6};
    return sprintf("%d/%d", n, elements w);
}

# G in an outer loop: the push runs in each pass, and the next pass reads the variable again
string sub row_g_outer() {
    list<int> l = (1, 2);
    if (never) { l := gl; }
    auto w;
    w := l;
    int n;
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 3; ++i) {
            n = l.size();
        }
        push l, 6;
    }
    return sprintf("%d/%d", n, elements w);
}

# G with a hash: its size and its keys are read in the loop
string sub row_g_hashval() {
    hash<auto> h = {"a": 1, "b": 2};
    if (never) { h := gh; }
    auto w;
    w := h;
    int n;
    int k;
    for (int i = 0; i < 3; ++i) {
        n = h.size();
        k = (keys h).size();
    }
    h.c = 3;
    return sprintf("%d/%d/%d", n, k, w.size());
}

# G with a hash whose key is read in the loop
string sub row_g_hashkey() {
    hash<string, int> h = {"a": 1, "b": 2};
    if (never) {
        hash<string, int> other = {"x": 0};
        h := other;
    }
    auto w;
    w := h;
    int n;
    for (int i = 0; i < 3; ++i) {
        n = h.a;
    }
    h.c = 3;
    return sprintf("%d/%d", n, w.size());
}

# the variable of a foreach loop whose list is read in an inner loop; the list and the variable are then replaced
string sub row_g_foreach() {
    log = ();
    list<list<D>> ll = ((new D("1"), new D("2")),);
    int n;
    foreach list<D> e in (ll) {
        for (int i = 0; i < 3; ++i) {
            n = e.size();
        }
        ll = ();
        e = ();
        mark();
    }
    log += "m2";
    return sprintf("%d:", n) + log.join(",");
}

# a list that a weak reference designates, read by index in a loop bounded by its size, then changed; in H1 the weak
# reference is taken before the loop, in H2 after it
string sub row_h_before() {
    list<int> l = (1, 2);
    auto w;
    w := l;
    int s;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    push l, 6;
    return sprintf("%d/%d", s, elements w);
}

string sub row_h_after() {
    list<int> l = (1, 2);
    int s;
    for (int i = 0; i < l.size(); ++i) {
        s += l[i];
    }
    auto w;
    w := l;
    push l, 6;
    return sprintf("%d/%d", s, elements w);
}

# the variable of a foreach loop that a weak reference designates, read in an inner loop and changed after it
string sub row_h_foreach() {
    list<list<int>> ll = ((1, 2), (3, 4, 5));
    int n;
    int s;
    int m;
    foreach list<int> e in (ll) {
        auto w;
        w := e;
        for (int i = 0; i < 3; ++i) {
            n += e.size();
        }
        for (int i = 0; i < e.size(); ++i) {
            s += e[i];
        }
        push e, 9;
        m += elements w;
    }
    return sprintf("%d/%d/%d", n, s, m);
}

# the map form of B for a variable of the top level of the program; the form of E (elements tl + elements (push tl,
# ...)) is left out: the IR interpreter keeps the read of a top-level local until the statement ends, an open item
list<hash<auto>> tl = mkh();
if (never) { tl := gl; }
auto tw;
tw := tl;
int tn = (map $1, tl).size() + elements (push tl, {"a": 6});
string top_b = sprintf("%d/%d", tn, elements tw);

list<string> out = ();
out += "A " + row_a();
out += "B " + row_b() + " " + row_b_int();
out += "S " + row_b_ops();
string c1 = row_c(1);
string c1rec = sprintf("%y", rec);
string c2 = row_c(0);
out += sprintf("C %s:%s %s:%y %s", c1, c1rec, c2, rec, row_c_break());
out += "D " + row_d() + " " + row_d_map() + " " + row_d_int();
out += "E " + row_e();
out += "F " + row_f();
out += "T " + top_b;
out += "G " + row_g() + " " + row_g_hash() + " " + row_g_outer() + " " + row_g_hashval() + " "
    + row_g_hashkey() + " " + row_g_foreach();
out += "H " + row_h_before() + " " + row_h_after() + " " + row_h_foreach();
printf("%s\n", out.join("; "));
