#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# functions that are imported from a Program with their signatures naming its declarations; every part is made with the
# source Program alive, and once more with the source Program deleted before the importing Program is parsed

%modern
%no-child-restrictions

const Src = "
class C { public { int i = 1; } }
class D { public { int i = 2; } }
class Box<T> { public { *T v; } }
hashdecl H { int i = 3; }
enum E { A = 1, B = 2 }
C sub ret_class() { return new C(); }
hash<H> sub ret_hashdecl() { return new hash<H>(); }
E sub ret_enum() { return E::B; }
list<C> sub ret_list() { return (new C(),); }
string sub par_class(C v) { return 'class'; }
string sub par_hashdecl(hash<H> v) { return 'hashdecl'; }
string sub par_enum(E v) { return 'enum'; }
string sub par_nothing(*C v) { return 'nothing'; }
string sub par_list(list<C> v) { return 'list'; }
string sub par_union(union<int, C> v) { return 'union'; }
string sub par_code(code<C()> v) { return 'code'; }
string sub par_generic(Box<C> v) { return 'generic'; }
string sub over(C v) { return 'over C'; }
string sub over(D v) { return 'over D'; }
string sub bound<T: C>(T v) { return 'bound'; }
string sub deflt<T = D>(int i, *T v) { return 'deflt'; }
auto sub value(string name) {
    switch (name) {
        case 'par_hashdecl': return new hash<H>();
        case 'par_enum': return E::A;
        case 'par_list': return (new C(),);
        case 'par_code': return \\ret_class();
        case 'par_generic': return new Box<C>();
        case 'over': return new D();
        case 'deflt': return 1;
    }
    return new C();
}
sub export_to(Program p, string name) { p.importFunction(name); }
sub export_as(Program p, string name, string as_name, bool inject) { p.importFunction(name, as_name, inject); }
";

const Returns = ("ret_class", "ret_hashdecl", "ret_enum", "ret_list");
const Params = ("par_class", "par_hashdecl", "par_enum", "par_nothing", "par_list", "par_union", "par_code",
    "par_generic", "over", "bound", "deflt");

Program sub get_source() {
    Program p(PO_MODERN);
    p.parse(Src, "source");
    return p;
}

# calls a function of the importing Program: the string that it returns, or that there was a value, or the error
string sub call(Program p, string name, *list<auto> args) {
    try {
        auto rv = p.callFunctionArgs(name, args);
        return rv.typeCode() == NT_STRING ? rv : (exists rv ? "returned" : "no value");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# parses code into the importing Program
string sub parse_code(Program p, string src) {
    try {
        p.parse(src, "importing");
        return "parsed";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

# the return type and each kind of parameter type
sub types(bool deleted) {
    foreach string name in (Returns + Params) {
        *Program p = get_source();
        Program importing(PO_MODERN);
        p.callFunction("export_to", importing, name);
        bool param = !name.startsWith("ret_");
        auto value = param && !deleted ? p.callFunction("value", name) : 1;
        if (deleted) {
            delete p;
        }
        string rc = parse_code(importing, param
            ? "auto sub f(auto v) { auto rv = " + name + "(v); return rv; }"
            : "auto sub f(auto v) { auto rv = " + name + "(); return rv; }");
        printf("%s: %s, %s\n", name, rc, call(importing, "f", (value,)));
    }
}

# a call that no variant takes: the error names both signatures
sub no_variant(bool deleted) {
    *Program p = get_source();
    Program importing(PO_MODERN);
    p.callFunction("export_to", importing, "over");
    if (deleted) {
        delete p;
    }
    printf("no variant: %s\n", parse_code(importing, "auto sub f() { return over('text'); }"));
}

# the code that makes the call is parsed first, and compiled only afterwards
sub parsed_before(bool deleted) {
    foreach string name in ("ret_class", "par_class", "bound") {
        *Program p = get_source();
        Program importing(PO_MODERN);
        p.callFunction("export_to", importing, name);
        string rc = parse_code(importing, "auto sub f(auto v) { return " + name + "(" + (name == "ret_class" ? "" : "v")
            + "); }");
        auto value = deleted ? 1 : p.callFunction("value", name);
        if (deleted) {
            delete p;
        }
        printf("parsed before, %s: %s, %s\n", name, rc, call(importing, "f", (value,)));
    }
}

# another name, a namespace, and an injected function
sub names(bool deleted) {
    foreach string name in ("other", "Ns::other", "injected") {
        *Program p = get_source();
        Program importing(PO_MODERN | PO_ALLOW_INJECTION);
        p.callFunction("export_as", importing, "ret_class", name, name == "injected");
        if (deleted) {
            delete p;
        }
        string rc = parse_code(importing, "auto sub f() { auto rv = " + name + "(); return rv; }");
        printf("%s: %s, %s\n", name, rc, call(importing, "f"));
    }
}

# the importing Program gives the function to a third one
sub imported_again(bool deleted) {
    *Program p = get_source();
    *Program second = new Program(PO_MODERN);
    second.parse("sub export_to(Program p, string name) { p.importFunction(name); }", "second");
    Program third(PO_MODERN);
    foreach string name in ("ret_class", "bound") {
        p.callFunction("export_to", second, name);
        second.callFunction("export_to", third, name);
    }
    auto value = deleted ? 1 : p.callFunction("value", "bound");
    if (deleted) {
        delete p;
        delete second;
    }
    string rc = parse_code(third, "auto sub f(auto v) { auto rv = ret_class(); return bound(v); }");
    printf("imported again: %s, %s\n", rc, call(third, "f", (value,)));
}

# the texts of the signatures, which are the same after the deletion
our hash<string, string> Texts = {};

sub texts(bool deleted) {
    *Program p = get_source();
    Program importing(PO_MODERN);
    map p.callFunction("export_to", importing, $1), ("ret_list", "par_union", "par_generic");
    if (deleted) {
        delete p;
    }
    importing.parse("%requires reflection
        string sub f(string name) {
            FunctionVariant v = Function::forName(name).getVariants()[0];
            return v.getReturnTypeString() + ' (' + v.getParamString() + ')';
        }", "importing");
    foreach string name in ("ret_list", "par_union", "par_generic") {
        string text = importing.callFunction("f", name);
        if (!deleted) {
            Texts{name} = text;
        }
        printf("text of %s: %y %y\n", name, text.size() > 5, text == Texts{name});
    }
}

string sub call_reference(code c) {
    try {
        return exists c() ? "returned" : "no value";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a reference to the imported function that is left after both Programs
sub reference(bool deleted) {
    *Program p = get_source();
    *Program importing = new Program(PO_MODERN);
    p.callFunction("export_to", importing, "ret_class");
    importing.parse("auto sub f() { return \\ret_class(); }", "importing");
    code c = importing.callFunction("f");
    if (deleted) {
        delete p;
        delete importing;
    }
    printf("reference: %s\n", call_reference(c));
}

# two Programs that import from each other, deleted in both orders
sub each_other(bool first) {
    *Program a = get_source();
    *Program b = get_source();
    a.callFunction("export_as", b, "ret_class", "other", False);
    b.callFunction("export_as", a, "ret_class", "other", False);
    if (first) {
        delete a;
    } else {
        delete b;
    }
    Program left = first ? b : a;
    printf("each other: %s, %s\n", call(left, "other"), call(left, "ret_class"));
}

# the compiled modes need the options of %modern, which the Programs do not get from this one
printf("mode: %d\n", (new Program(PO_MODERN)).getExecMode());
foreach bool deleted in ((False, True)) {
    printf("deleted: %y\n", deleted);
    types(deleted);
    no_variant(deleted);
    parsed_before(deleted);
    names(deleted);
    imported_again(deleted);
    texts(deleted);
    reference(deleted);
    each_other(deleted);
}
printf("end\n");
