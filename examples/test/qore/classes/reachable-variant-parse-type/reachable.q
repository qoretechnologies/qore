%modern

# The parse-time type of a call of a method that a subclass overrides with a narrower return type, against what the
# call runs (qore#8519): B::m(int) returns *int (NOTHING for 1) and S::m(int) returns int; the access of S::m and the
# class that makes the call vary
const Heads = (
    ("outside", ""),
    ("unrelated", "class W"),
    ("subclass of S", "class W inherits S"),
    ("sibling", "class W inherits B"),
);

#! the type that the parser gives the result of s.m(a), named by the error of an assignment that no type accepts
#! ("unknown" if the parser accepts it: the type is not known)
string sub parse_type(string src) {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
    try {
        p.parse(src, "probe");
        return "unknown";
    } catch (hash<ExceptionInfo> ex) {
        *list<string> m = (ex.desc =~ x/type '([^']+)'/);
        return m ? m[0] : "error: " + ex.desc;
    }
}

#! what the call returns, or the error that it raises
string sub run_result(string src) {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
    try {
        p.parse(src, "probe");
        return sprintf("%y", p.callFunction("go"));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! one line for each combination of the access of S::m and the calling class
string sub probes() {
    list<string> out;
    foreach string access in ("public", "private", "private:internal") {
        foreach list<string> h in (Heads) {
            string classes = sprintf("class B { public *int m(int i) { return i > 0 ? NOTHING : 1; } } "
                "class S inherits B { %s int m(int i) { return 7; } } ", access);
            string typed = h[1] == "" ? "sub f(S s, auto a) { list<string> l = s.m(a); }"
                : h[1] + " { static f(S s, auto a) { list<string> l = s.m(a); } }";
            string run = h[1] == ""
                ? "auto sub f(S s, auto a) { return s.m(a); } auto sub go() { return f(new S(), 1); }"
                : h[1] + " { static auto f(S s, auto a) { return s.m(a); } } auto sub go() { return W::f(new S(), 1); }";
            string pt = parse_type(classes + typed);
            string rr = run_result(classes + run);
            # a call that runs the variant of S has the type int; every other call has a type that covers NOTHING
            # (*int) or no known type, which the parser accepts: it is never int
            if (rr != "7" && pt == "int") {
                pt = "WRONG-int";
            } else if (access == "private" && pt != "int") {
                # a private variant of S that the caller cannot use is selected at run time and raises an error: the
                # type is *int or not known, depending on the parser
                pt = "not-int";
            }
            out += sprintf("%s/%s=%s:%s", access, h[0], pt, rr);
        }
    }
    return out.join("|");
}
