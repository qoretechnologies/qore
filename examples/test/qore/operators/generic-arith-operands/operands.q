%modern
%disable-warning invalid-operation
%disable-warning non-existent-method-call

# Copyright 2026 Qore Technologies, s.r.o.

# prints the results of the generic arithmetic and bitwise operators (+, -, *, &, |, ^ on operands whose types are not
# known, the AddAny, SubAny, MulAny, AndAny, OrAny and XorAny opcodes of IR) for every pair of the operands below, as
# expressions on untyped locals, as calls of functions with untyped parameters, and for operands of or-nothing types
# (*int, *float) as parameters, references, globals and members (qore#8275); every mode must print the AST output

%include values.qc

class Holder {
    public {
        *int a;
        *int b;
        *float fa;
        *float fb;
    }
}

# prints a result with its type, telling -0.0 from 0.0; a NaN is printed without its sign, which an invalid operation
# (0.0 * inf) gives as the processor's default NaN: negative on x86_64, positive on aarch64
sub show(string label, auto v) {
    string t = v.type();
    string s;
    if (t == "float") {
        if (v != v) {
            s = "nan";
        } else {
            s = sprintf("%.17g", v);
            # Keep the float marker used in operands.expected even when %g omits the decimal point.
            if (s !~ /[.e]/) {
                s += ".0";
            }
        }
    } else if (t == "object") {
        s = sprintf("object<%s>", v.className());
    } else {
        s = sprintf("%y", v);
    }
    printf("%s: %s %s\n", label, t, s);
}

sub showError(string label, hash<ExceptionInfo> ex) {
    printf("%s: exception %s\n", label, ex.err);
}

# the operators on untyped locals
sub locals(list<auto> vals) {
    for (int i = 0; i < vals.size(); ++i) {
        for (int j = 0; j < vals.size(); ++j) {
            auto l = vals[i];
            auto r = vals[j];
            string p = Names[i] + " " + Names[j];
            try { show("+ " + p, l + r); } catch (hash<ExceptionInfo> ex) { showError("+ " + p, ex); }
            try { show("- " + p, l - r); } catch (hash<ExceptionInfo> ex) { showError("- " + p, ex); }
            try { show("* " + p, l * r); } catch (hash<ExceptionInfo> ex) { showError("* " + p, ex); }
            try { show("& " + p, l & r); } catch (hash<ExceptionInfo> ex) { showError("& " + p, ex); }
            try { show("| " + p, l | r); } catch (hash<ExceptionInfo> ex) { showError("| " + p, ex); }
            try { show("^ " + p, l ^ r); } catch (hash<ExceptionInfo> ex) { showError("^ " + p, ex); }
        }
    }
}

auto sub add(auto a, auto b) { return a + b; }
auto sub sub_(auto a, auto b) { return a - b; }
auto sub mul(auto a, auto b) { return a * b; }
auto sub band(auto a, auto b) { return a & b; }
auto sub bor(auto a, auto b) { return a | b; }
auto sub bxor(auto a, auto b) { return a ^ b; }

# the operators in functions with untyped parameters
sub calls(list<auto> vals) {
    hash<string, code> ops = {"+": \add(), "-": \sub_(), "*": \mul(), "&": \band(), "|": \bor(), "^": \bxor()};
    for (int i = 0; i < vals.size(); ++i) {
        for (int j = 0; j < vals.size(); ++j) {
            string p = Names[i] + " " + Names[j];
            foreach hash<auto> op in (ops.pairIterator()) {
                string label = "call " + op.key + " " + p;
                try {
                    show(label, op.value(vals[i], vals[j]));
                } catch (hash<ExceptionInfo> ex) {
                    showError(label, ex);
                }
            }
        }
    }
}

auto sub iadd(*int a, *int b) { return a + b; }
auto sub isub(*int a, *int b) { return a - b; }
auto sub imul(*int a, *int b) { return a * b; }
auto sub iand(*int a, *int b) { return a & b; }
auto sub ior(*int a, *int b) { return a | b; }
auto sub ixor(*int a, *int b) { return a ^ b; }
auto sub fadd(*float a, *float b) { return a + b; }
auto sub fsub(*float a, *float b) { return a - b; }
auto sub fmul(*float a, *float b) { return a * b; }
auto sub fiadd(*float a, *int b) { return a + b; }
auto sub fisub(*int a, *float b) { return a - b; }
auto sub fimul(*float a, *int b) { return a * b; }
auto sub radd(reference<*int> a, reference<*int> b) { return a + b; }
auto sub rsub(reference<*int> a, reference<*int> b) { return a - b; }
auto sub rmul(reference<*int> a, reference<*int> b) { return a * b; }
auto sub rband(reference<*int> a, reference<*int> b) { return a & b; }

our *int ga;
our *int gb;
our *float gfa;
our *float gfb;

auto sub gadd() { return ga + gb; }
auto sub gsub() { return ga - gb; }
auto sub gmul() { return ga * gb; }
auto sub gxor() { return ga ^ gb; }
auto sub gfadd() { return gfa + gfb; }
auto sub gfsub() { return gfa - gfb; }
auto sub gfmul() { return gfa * gfb; }

auto sub madd(Holder h) { return h.a + h.b; }
auto sub msub(Holder h) { return h.a - h.b; }
auto sub mmul(Holder h) { return h.a * h.b; }
auto sub mor(Holder h) { return h.a | h.b; }
auto sub mfadd(Holder h) { return h.fa + h.fb; }
auto sub mfsub(Holder h) { return h.fa - h.fb; }
auto sub mfmul(Holder h) { return h.fa * h.fb; }

# the operators on operands of or-nothing types
sub optional() {
    list<*int> ints = (NOTHING, 0, 1, -1, 7, 140737488355327, -140737488355328, 140737488355328, 3037000500,
        9223372036854775807, -9223372036854775807 - 1);
    list<*float> floats = (NOTHING, 0.0, -0.0, 1.5, -2.25, @nan@, @inf@, -@inf@, -3e307);
    Holder h();
    foreach *int a in (ints) {
        foreach *int b in (ints) {
            string p = sprintf("%y %y", a, b);
            show("*int + " + p, iadd(a, b));
            show("*int - " + p, isub(a, b));
            show("*int * " + p, imul(a, b));
            show("*int & " + p, iand(a, b));
            show("*int | " + p, ior(a, b));
            show("*int ^ " + p, ixor(a, b));
            *int x = a;
            *int y = b;
            show("ref + " + p, radd(\x, \y));
            show("ref - " + p, rsub(\x, \y));
            show("ref * " + p, rmul(\x, \y));
            show("ref & " + p, rband(\x, \y));
            ga = a;
            gb = b;
            show("global + " + p, gadd());
            show("global - " + p, gsub());
            show("global * " + p, gmul());
            show("global ^ " + p, gxor());
            h.a = a;
            h.b = b;
            show("member + " + p, madd(h));
            show("member - " + p, msub(h));
            show("member * " + p, mmul(h));
            show("member | " + p, mor(h));
        }
        foreach *float b in (floats) {
            string p = sprintf("%y %y", a, b);
            show("*float + *int " + p, fiadd(b, a));
            show("*int - *float " + p, fisub(a, b));
            show("*float * *int " + p, fimul(b, a));
        }
    }
    foreach *float a in (floats) {
        foreach *float b in (floats) {
            string p = sprintf("%y %y", a, b);
            show("*float + " + p, fadd(a, b));
            show("*float - " + p, fsub(a, b));
            show("*float * " + p, fmul(a, b));
            gfa = a;
            gfb = b;
            show("global float + " + p, gfadd());
            show("global float - " + p, gfsub());
            show("global float * " + p, gfmul());
            h.fa = a;
            h.fb = b;
            show("member float + " + p, mfadd(h));
            show("member float - " + p, mfsub(h));
            show("member float * " + p, mfmul(h));
        }
    }
}

# the operators convert some operands to dates in the local time zone (ex: NOTHING + a date); the expected output is
# that of this zone, whatever the zone of the machine
TimeZone::setRegion("Europe/Prague");

list<auto> vals = operands();
locals(vals);
calls(vals);
optional();
