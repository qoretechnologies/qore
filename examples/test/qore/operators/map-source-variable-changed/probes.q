# probes of map-source-variable-changed.qtest: map (also with a select expression, and a hash map), select, foldl and
# foreach over a list held by a variable, whose expression assigns, removes or changes the variable while the loop
# runs: the loop iterates the list that the variable held when it started, as in the AST interpreter; the variables
# are also the target of a weak assignment in the code, which never runs; the program prints one line

%modern
%allow-weak-references

our list<auto> gl;

class C {
    public {
        list<auto> l;
    }

    string row(string chg) {
        l = mk();
        if (chg == "never") {
            l := gl;
        }
        return res(map step($1, \l, chg), l);
    }
}

list<auto> sub mk() {
    return map sprintf("e%d", $1), xrange(1, 5);
}

#! changes the list at the first element; returns the element as a string
string sub step(auto v, reference<list<auto>> l, string chg) {
    if (v === "e1") {
        switch (chg) {
            case "assign": l = ("x", "y"); break;
            case "remove": remove l; break;
            case "splice": splice l, 0, 3; break;
            case "push": push l, "e6"; break;
            case "elem": l[1] = "z"; break;
        }
    }
    return v ?? "_";
}

string sub res(auto r) {
    return r.typeCode() == NT_LIST ? (map $1 ?? "_", r).join("") : sprintf("%y", r);
}

string sub fn_rows(string chg) {
    list<string> out = ();
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        out += res(map step($1, \l, chg), l);
    }
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        out += res(map $1, l, step($1, \l, chg) != "");
    }
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        out += res(keys (map {step($1, \l, chg): True}, l));
    }
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        out += res(select l, step($1, \l, chg) != "");
    }
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        out += res(foldl $1 + step($2, \l, chg), l);
    }
    {
        list<auto> l = mk();
        if (chg == "never") { l := gl; }
        list<string> s = ();
        foreach auto v in (l) { s += step(v, \l, chg); }
        out += res(s);
    }
    {
        C c();
        out += c.row(chg);
    }
    {
        # another variable designates the list with a weak reference: a change through the variable of the loop is
        # seen through the weak reference as in the AST interpreter
        list<auto> l = mk();
        list<auto> w;
        w := l;
        list<auto> r = map step($1, \l, chg), l;
        out += sprintf("%s/%s/%s", res(r), res(l), res(w));
    }
    {
        gl = mk();
        if (chg == "never") { gl := ARGV; }
        out += res(map step($1, \gl, chg), gl);
    }
    return out.join(" ");
}

#! records the destruction of an element of a list
class D {
    private {
        string n;
        reference<list<string>> log;
    }

    constructor(string n, reference<list<string>> log) {
        self.n = n;
        self.log = \log;
    }

    destructor() {
        log += "d" + n;
    }

    string n() {
        return n;
    }
}

#! changes the variable that holds an iterator object at the first element
string sub istep(auto v, reference<auto> it) {
    if (v === "e1") {
        it = NOTHING;
    }
    return v;
}

#! assigns the variable at the first element and raises an exception at the third
string sub xstep(auto v, reference<list<auto>> l) {
    if (v === "e1") {
        l = ("x", "y");
    } else if (v === "e3") {
        throw "STOP", v;
    }
    return v;
}

string sub x_rows() {
    list<string> out = ();
    {
        list<auto> l = mk();
        if (!l) { l := gl; }
        try { list<auto> r = map xstep($1, \l), l; out += res(r); } catch (hash<ExceptionInfo> ex) { out += ex.err; }
        l = mk();
        try { list<auto> r = map $1, l, xstep($1, \l) != ""; out += res(r); } catch (hash<ExceptionInfo> ex) {
            out += ex.err;
        }
        l = mk();
        try { hash<auto> r = map {xstep($1, \l): True}, l; out += res(keys r); } catch (hash<ExceptionInfo> ex) {
            out += ex.err;
        }
        l = mk();
        try { list<auto> r = select l, xstep($1, \l) != ""; out += res(r); } catch (hash<ExceptionInfo> ex) {
            out += ex.err;
        }
        l = mk();
        list<auto> m = mk();
        try {
            list<auto> r = map (map xstep($1, \m), m), l;
            out += res(r);
        } catch (hash<ExceptionInfo> ex) {
            out += ex.err;
        }
    }
    out += x_fn();
    return out.join(" ");
}

string sub x_fn() {
    list<auto> l = mk();
    if (!l) { l := gl; }
    string rv = "on_exit";
    on_exit rv += "x";
    try {
        return res(map xstep($1, \l), l);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! an iterator object held by the variable, and the destruction of the elements of a list that the expression replaces
string sub o_rows() {
    list<string> out = ();
    {
        auto it = new ListIterator(mk());
        if (it === True) { it := gl; }
        list<auto> r = map istep($1, \it), it;
        out += res(r) + "/" + res(it);
    }
    {
        list<string> log = ();
        list<auto> l = map new D(sprintf("%d", $1), \log), xrange(1, 4);
        if (!l) { l := gl; }
        list<auto> r = map (log += "v" + $1.n(), (l = ())), l;
        log += "end";
        delete r;
        log += "r";
        out += log.join(",");
    }
    return out.join(" ");
}

list<string> out = ();
foreach string chg in (("assign", "remove", "splice", "push", "elem")) {
    # the same forms in the code at the top level of the program
    list<auto> l = mk();
    if (chg == "never") { l := gl; }
    string top = res(map step($1, \l, chg), l);
    l = mk();
    string top_sel = res(map $1, l, step($1, \l, chg) != "");
    l = mk();
    string top_hash = res(keys (map {step($1, \l, chg): True}, l));
    out += sprintf("%s: %s %s %s %s", chg, top, top_sel, top_hash, fn_rows(chg));
}
out += "throw: " + x_rows();
out += "objects: " + o_rows();
printf("%s\n", out.join("; "));
