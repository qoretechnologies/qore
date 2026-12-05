# -*- mode: qore; indent-tabs-mode: nil -*-
# probes of runtime-call-parse-type.qtest (qore#8489): the parse-time type of a method call that is resolved at run time
# covers the variants of the ancestor classes that no variant of a descendant overrides

%modern

#! the classes that the probes use
const Classes = "
class B { int m(int i) { return 1; } string o(int i) { return 'B.o'; } int same(int i) { return 2; } }
class S inherits B {
    string m(string s) { return 'S.m'; }
    string o(int i) { return 'S.o'; }
    int same(int i) { return 3; }
}
class C inherits S { bool m(bool b) { return True; } }
# every variant that can be selected returns int
class B2 { int m(int i) { return 1; } }
class S2 inherits B2 { int m(string s) { return 2; } }
# the overriding variant returns a narrower type than the one that it overrides: the call has the narrower type
class B3 { *int m(int i) { return 1; } }
class S3 inherits B3 { int m(int i) { return 2; } }
";

#! the error that parsing the code gives, or the result of calling its function "f" with the argument, or "OK" for
#! none
string sub parse_and_call(string code, auto arg) {
    Program p(PO_NEW_STYLE | PO_STRICT_TYPES);
    try {
        p.parse(Classes + code, "runtime-call-parse-type");
    } catch (hash<ExceptionInfo> ex) {
        # the type of the call, without the location of the error
        return ex.err + ": " + (ex.desc =~ x/(type '[^']*'|is [a-z<>]+[^ ]*)$/)[0];
    }
    if (exists arg) {
        try {
            return sprintf("%y", p.callFunction("f", arg));
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
    return "OK";
}

string sub probes() {
    list<string> l = (
        # a variant of the parent class is selected for 1, the subclass's for "x"
        parse_and_call("int sub f(auto a) { S s(); int v = s.m(a); return v; }", 1),
        parse_and_call("string sub f(auto a) { S s(); string v = s.m(a); return v; }", "x"),
        # the call has no type that the parser can check: both of these parse, the run-time check catches the value
        parse_and_call("string sub f(auto a) { S s(); string v = s.m(a); return v; }", 1),
        parse_and_call("int sub f(auto a) { S s(); int v = s.m(a); return v; }", "x"),
        # the union of three levels
        parse_and_call("auto sub f(auto a) { C c(); int v = c.m(a); return v; }", 1),
        # overridden variants of the parent class are not selected, and do not widen the type of the call
        parse_and_call("string sub f(auto a) { S s(); string v = s.o(a); return v; }", 1),
        parse_and_call("int sub f(auto a) { S s(); int v = s.same(a); return v; }", 1),
        parse_and_call("sub f(auto a) { S s(); string v = s.same(a); }", NOTHING),
        parse_and_call("sub f(auto a) { S3 s(); int v = s.m(a); }", NOTHING),
        # the type is still checked when every variant that can be selected has it
        parse_and_call("sub f(auto a) { S2 s(); string v = s.m(a); }", NOTHING),
        parse_and_call("sub f(auto a) { B2 s(); string v = s.m(a); }", NOTHING),
        parse_and_call("sub f(auto a) { S3 s(); string v = s.m(a); }", NOTHING),
    );
    return foldl $1 + "|" + $2, l;
}
