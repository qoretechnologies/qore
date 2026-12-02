%modern
%disable-warning invalid-operation

# Copyright 2026 Qore Technologies, s.r.o.

# prints for each generic arithmetic and bitwise operator (the AddAny, SubAny, MulAny, AndAny, OrAny and XorAny opcodes
# of IR) and each pair of operands how the IR interpreter evaluated it: "<op> <left> <right>: <fast> <node>", the
# evaluations without and with an AST operator node (dbg_ir_generic_arith_fast_evals() and
# dbg_ir_generic_arith_node_evals(), registered in a library-debug build; qore#8275); run with --exec-mode=ir

%include values.qc

# the operators on untyped locals, each one evaluated alone between two readings of the counters
sub locals(list<auto> vals) {
    for (int i = 0; i < vals.size(); ++i) {
        for (int j = 0; j < vals.size(); ++j) {
            auto l = vals[i];
            auto r = vals[j];
            string p = Names[i] + " " + Names[j];
            int f;
            int n;
            auto v;

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l + r; } catch () {}
            show("+ " + p, f, n);

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l - r; } catch () {}
            show("- " + p, f, n);

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l * r; } catch () {}
            show("* " + p, f, n);

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l & r; } catch () {}
            show("& " + p, f, n);

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l | r; } catch () {}
            show("| " + p, f, n);

            f = call_function("dbg_ir_generic_arith_fast_evals");
            n = call_function("dbg_ir_generic_arith_node_evals");
            try { v = l ^ r; } catch () {}
            show("^ " + p, f, n);
        }
    }
}

auto sub iadd(*int a, *int b) { return a + b; }
auto sub fmul(*float a, *float b) { return a * b; }

# operands of or-nothing types (the lowering's generic opcodes for operands that may both be NOTHING, qore#5937)
sub optional() {
    foreach *int a in ((NOTHING, 3)) {
        foreach *int b in ((NOTHING, 4)) {
            int f = call_function("dbg_ir_generic_arith_fast_evals");
            int n = call_function("dbg_ir_generic_arith_node_evals");
            iadd(a, b);
            show(sprintf("*int + %y %y", a, b), f, n);
        }
    }
    foreach *float a in ((NOTHING, 1.5)) {
        foreach *float b in ((NOTHING, -2.0)) {
            int f = call_function("dbg_ir_generic_arith_fast_evals");
            int n = call_function("dbg_ir_generic_arith_node_evals");
            fmul(a, b);
            show(sprintf("*float * %y %y", a, b), f, n);
        }
    }
}

sub show(string label, int f, int n) {
    # read into int locals first: the subtraction of an untyped call result would be a generic operation itself
    int cf = call_function("dbg_ir_generic_arith_fast_evals");
    int cn = call_function("dbg_ir_generic_arith_node_evals");
    int df = cf - f;
    int dn = cn - n;
    printf("%s: %d %d\n", label, df, dn);
}

locals(operands());
optional();
