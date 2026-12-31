# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of generic-class-casts.qtest: casts to generic classes that a compiled program reads from its file: casts of
# lvalues, of default arguments, and those of code that runs with a debugger attached

%modern
%allow-debugger

class Box<T> {
    public { T v; }
    constructor(T n) { v = n; }
    T get() { return v; }
}

class Stepper inherits DebugProgram {
    onAttach(ProgramControl pgm, reference rs, reference rts) { rs = DebugStep; }
    onDetach(ProgramControl pgm, reference rs, reference rts) {}
    onStep(ProgramControl pgm, int block, *int sid, *int bid, reference flow, reference rs, reference rts) {
        rs = DebugStep;
    }
    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) { rs = DebugStep; }
    onFunctionExit(ProgramControl pgm, int sid, reference result, reference rs, reference rts) { rs = DebugStep; }
    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
        rs = DebugStep;
    }
    onExit(ProgramControl pgm, int sid, reference result, reference rs, reference rts) { rs = DebugStep; }
}

auto sub int_box() { return new Box<int>(5); }
auto sub string_box() { return new Box<string>("a"); }

auto sub default_same(auto v = cast<Box<int>>(int_box())) { return v.get(); }
auto sub default_other(auto v = cast<Box<int>>(string_box())) { return v.get(); }
auto sub default_wildcard(auto v = cast<Box<?>>(string_box())) { return v.get(); }

auto sub lvalue_same() {
    auto b = int_box();
    cast<Box<int>>(b).v = 6;
    return b.get();
}

auto sub lvalue_other() {
    auto b = string_box();
    cast<Box<int>>(b).v = 6;
    return b.get();
}

auto sub value_same() { return cast<Box<int>>(int_box()).get(); }
auto sub value_other() { return cast<Box<int>>(string_box()).get(); }
auto sub value_parameter<T>(auto v) { return cast<Box<T>>(v).get(); }

#! prints the value of the call, or the code of the exception that it raised
sub show(string label, code c) {
    try {
        printf("%s: %y\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", label, ex.err);
    }
}

sub run_cases() {
    show("a default argument", auto sub () { return default_same(); });
    show("a default argument, another type argument", auto sub () { return default_other(); });
    show("a default argument, any type argument", auto sub () { return default_wildcard(); });
    show("an lvalue", auto sub () { return lvalue_same(); });
    show("an lvalue, another type argument", auto sub () { return lvalue_other(); });
    show("a value", auto sub () { return value_same(); });
    show("a value, another type argument", auto sub () { return value_other(); });
    show("a type parameter", auto sub () { return value_parameter<string>(string_box()); });
    show("a type parameter, another type argument", auto sub () { return value_parameter<int>(string_box()); });
}

printf("without a debugger\n");
run_cases();

printf("with a debugger\n");
Stepper stepper();
ProgramControl pc = ProgramControl::getProgram();
Counter done(1);
background sub () {
    on_exit done.dec();
    stepper.addProgram(pc);
    on_exit stepper.removeProgram(pc);
    call_function("run_cases");
}();
done.waitForZero();
