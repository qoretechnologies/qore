# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Generates class hierarchies with overloaded methods, and calls of them, from a seed (qore#9756)
/** Every variant returns a number of its own, so the output of a call tells which variant was selected.  The same seed
    gives the same code on every platform: the class has a random number generator of its own.
*/
class OverloadGenerator {
    public {
        #! the declarations that the hierarchies and their calls use
        const Common = "class A { }
class B inherits A { }
class O { public { string name = 'nm'; int num = 5; auto any = 'an'; } }
string sub fs(string s) { return s; }
string sub cs(auto s) { return s; }
int sub fi(int i) { return i; }
hash<auto> sub fh(hash<auto> h) { return h; }
auto sub fa(auto v) { return v; }
A sub foa() { return new B(); }
B sub fob() { return new B(); }
";

        #! the parameters of the code that makes the calls, and the arguments given for them
        const Decl = "string s, int i, float x, list<auto> l, hash<auto> h, auto au, auto aui, auto auh, A oa, B ob, "
            "A oab, date dt, binary bin, O ox";
        const Args = "'y', 1, 2.5, (1, 2), {'a': 'sv', 'k': 1}, 'z', 3, {'x': 1.5}, new A(), new B(), new B(), "
            "2021-02-03, <abcd>, new O()";
    }

    private {
        # the types of the parameters; some are given more than once to make them more frequent
        const Types = ("int", "float", "string", "auto", "auto", "*string", "*int", "data", "*data", "hash<auto>",
            "*hash<auto>", "list<auto>", "softint", "softstring", "number", "bool", "A", "B", "*A", "softlist<auto>",
            "date", "binary", "float", "string", "auto", "*auto");
        # the parameters after them that a call does not have to give
        const Optional = ("*hash<auto> %s", "*int %s", "*string %s", "*data %s", "int %s = 7", "string %s = 'd'",
            "*list<auto> %s", "bool %s = True", "auto %s");
        # argument expressions: most have a type that the parser knows, but not as the type of a variable or constant
        const Strings = ("'lit'", "s", "'x' + s", "s + s", "'x' + i", "s[0..0]", "i ? 'x' + s : s", "s ?? 'q'",
            "fs(s)", "(s2 = 'x' + s)", "('a' + s + 'b')", "trim(s)", "s.upr()", "sprintf('%s', s)", "ox.name",
            "cs('x' + s)");
        const Ints = ("1", "i", "i + 1", "i * 2", "-i", "s.size()", "i ? i + 1 : i", "++i2", "fi(i)", "i & 3",
            "l.size()", "int(s)", "ox.num");
        const Floats = ("1.5", "x", "x + 1.0", "i + x", "x * i", "-x", "float(i)");
        const Hashes = ("{'a': 1}", "h", "h + {'b': 1}", "{'a': s}", "fh(h)", "h - 'a'");
        const Lists = ("(1, 2)", "l", "l + 1", "l + l", "(map $1 + 1, l)", "(select l, $1)", "(s, i)");
        const Untyped = ("au", "aui", "h.a", "l[0]", "auh.x", "fa(s)", "fa(i)", "fa('x' + s)", "i ? s : i",
            "fa(NOTHING)", "ox.any");
        const Objects = ("new A()", "new B()", "oa", "ob", "oab", "i ? oa : ob", "foa()", "fob()", "cast<A>(ob)",
            "cast<B>(oab)");
        const Others = ("i == 1", "!i", "s == 'y'", "1.5n", "i + 1n", "bin", "bin + bin", "2020-01-01", "dt",
            "dt + 1D", "True", "NULL", "NOTHING", "binary(s)");
        const Groups = (Strings, Strings, Strings, Ints, Ints, Floats, Hashes, Lists, Untyped, Untyped, Objects,
            Others);
        # the calls made inside the last class of a hierarchy; "%s" is the arguments, "C" the class, "P" the first class
        const Inside = {
            "own": "m(%s)", "self": "self.m(%s)", "parent": "P::m(%s)", "static": "f(%s)", "qualified": "C::f(%s)",
            "closure": "(auto sub () { return f(%s); })()", "method-closure": "(auto sub () { return m(%s); })()",
            "nested-closure": "(auto sub () { code n = auto sub () { return C::f(%s); }; return n(); })()",
        };
        const InsideStatic = ("static", "qualified", "closure", "nested-closure");
        # the calls made outside the class
        const Outside = {
            "static": "C::f(%s)", "object": "o.m(%s)", "function": "fn_N(%s)", "middle": "Q::f(%s)",
        };

        int state;
        int variants = 0;
        # the signatures declared in the scope
        hash<string, bool> declared;
    }

    constructor(int seed) {
        state = seed & 0x7fffffff;
        # near seeds give near first values
        map next(2), xrange(10);
    }

    #! Returns the code of a hierarchy, one declaration or call in each line
    /** A line of a call starts with \c "    try"; such a line can be removed if the call does not parse, and the others
        stay.  <tt>run_<i>name</i>()</tt> makes the calls and prints a line for each: the name of the hierarchy, of the
        call, and the number of the variant or the error.
    */
    list<string> generate(string name) {
        # the number of parameters that each variant has at least
        int n = next(3) ? 1 : 2;
        int depth = next(2) + 2;
        list<string> names = (map sprintf("%s_%d", name, $1), xrange(depth));
        *string second = next(3) ? NOTHING : name + "_X";
        list<string> rv();
        if (second) {
            declared = {};
            rv += sprintf("class %s {", second);
            rv += (map variant("static ", "f", n), xrange(next(2) + 1));
            rv += variant("", "m", n);
            rv += "}";
        }
        for (int d = 0; d < depth; ++d) {
            bool last = d == depth - 1;
            declared = {};
            list<string> parents = d ? (names[d - 1],) : ();
            if (last && second) {
                splice parents, next(2), 0, second;
            }
            rv += sprintf("class %s %s{", names[d], parents
                ? "inherits " + (map access() + $1, parents).join(", ") + " " : "");
            # a last class with one variant of its own is the case of qore#9756
            foreach string m in ("f", "m") {
                int count = last && next(4) ? 1 : (d && !last ? next(4) : next(3) + 1);
                rv += (map variant(m == "f" ? "static " : "", m, n), xrange(count));
            }
            if (last) {
                hash<string, string> subst = {"C": names[d], "P": names[0], "Q": names[d - 1], "N": name};
                # several calls and closures in one body: each must be bound with the class of the body
                list<string> given = (map arguments(n), xrange(4));
                rv += sprintf("    inside(%s) {", Decl);
                rv += "    string s2; int i2 = 0;";
                # the label of a call names its round and its form: no two calls of a hierarchy share one
                for (int r = 0; r < given.size(); ++r) {
                    string a = given[r];
                    rv += (map call(sprintf("%s in-%s-%d", name, $1.key, r), $1.value, a, subst),
                        Inside.pairIterator());
                }
                rv += "    }";
                rv += sprintf("    static insideStatic(%s) {", Decl);
                rv += "    string s2; int i2 = 0;";
                for (int r = 0; r < given.size(); ++r) {
                    string a = given[r];
                    rv += (map call(sprintf("%s st-%s-%d", name, $1, r), Inside{$1}, a, subst), InsideStatic);
                }
                rv += "    }";
            }
            rv += "}";
        }
        declared = {};
        rv += (map variant("sub", "fn_" + name, n), xrange(next(3) + 1));
        rv += sprintf("sub run_%s(%s) {", name, Decl);
        rv += sprintf("    string s2; int i2 = 0; %s o();", names.last());
        hash<string, string> subst = {"C": names.last(), "P": names[0], "Q": names[depth - 2], "N": name};
        for (int i = 0; i < 6; ++i) {
            string a = arguments(n);
            rv += (map call(name + " " + $1.key + i, $1.value, a, subst), Outside.pairIterator());
        }
        foreach string c in (("o.inside", names.last() + "::insideStatic")) {
            rv += sprintf("    %s(s, i, x, l, h, au, aui, auh, oa, ob, oab, dt, bin, ox);", c);
        }
        rv += "}";
        return select rv, $1 != "";
    }

    private int next(int n) {
        state = (state * 1103515245 + 12345) & 0x7fffffff;
        return (state >> 12) % n;
    }

    private auto pick(list<auto> l) {
        return l[next(l.size())];
    }

    private string access() {
        return pick(("", "", "private ", "private:internal "));
    }

    private string arguments(int n) {
        int count = n + pick((0, 0, 0, 0, 1, 1, 2, -1));
        return (map pick(pick(Groups)), xrange(count)).join(", ");
    }

    private string call(string label, string expr, string args, hash<string, string> subst) {
        # only the names of the template are replaced
        expr = regex_subst(expr, "\\bC::", subst.C + "::", RE_Global);
        expr = regex_subst(expr, "\\bP::", subst.P + "::", RE_Global);
        expr = regex_subst(expr, "\\bQ::", subst.Q + "::", RE_Global);
        expr = regex_subst(expr, "fn_N", "fn_" + subst.N, RE_Global);
        return sprintf("    try { printf(\"%s %%y\\n\", %s); } catch (hash<ExceptionInfo> ex) { "
            "printf(\"%s %%s\\n\", ex.err); }", label, sprintf(expr, args), label);
    }

    #! returns the declaration of a variant with a signature that the scope does not have, or an empty string
    private string variant(string kind, string name, int n) {
        for (int i = 0; i < 20; ++i) {
            list<string> types = (map pick(Types), xrange(n));
            list<string> params = (map sprintf("%s p%d", $1, $#), types);
            switch (next(6)) {
                case 0:
                case 1:
                    params += (map sprintf(pick(Optional), "o" + $1), xrange(next(2) + 1));
                    break;
                case 2:
                    params += "...";
                    break;
            }
            # types that the check for duplicate signatures takes as the same
            string key = name + (map regex_subst($1, "^(\\*|soft)", ""), types).join(",");
            if (declared{key}) {
                continue;
            }
            declared{key} = True;
            string modifier = kind == "sub" || next(10) > 2 ? "" : pick(("private ", "private ", "private:internal "));
            return sprintf("%s%sint %s%s(%s) { return %d; }", kind == "sub" ? "" : "    ",
                kind == "sub" ? "" : modifier + kind, kind == "sub" ? "sub " : "", name, params.join(", "), ++variants);
        }
        return "";
    }
}

#! Reads and compares the output of the generated calls
class OverloadOutput {
    #! Returns the result of each call in the output of a program: label -> variant or error
    /** @throw OVERLOAD-OUTPUT-ERROR a label is given twice: a later call would hide the result of an earlier one
    */
    static hash<string, string> parse(string output) {
        hash<string, string> rv;
        foreach string line in (output.split("\n")) {
            *list<*string> m = (line =~ x/^(\S+ \S+) (.*)$/);
            if (!m) {
                continue;
            }
            if (rv.hasKey(m[0])) {
                throw "OVERLOAD-OUTPUT-ERROR", sprintf("the label %y is given twice", m[0]);
            }
            rv{m[0]} = m[1];
        }
        return rv;
    }

    #! Returns the labels of the calls whose result differs, and of the calls that only one side has
    static list<string> diff(hash<string, string> exp, hash<string, string> got) {
        return (map $1, keys exp + (select keys got, !exp.hasKey($1)), exp{$1} !== got{$1});
    }
}
