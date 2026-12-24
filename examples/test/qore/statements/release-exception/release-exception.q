#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a plain statement that releases a value whose destructor raises an exception, in a block with handlers: the handlers
# that are registered run, one that the block does not reach does not, and no statement after it runs (qore#9915);
# release-exception.qtest runs it in every execution mode, where its output must be that of the AST interpreter; the
# argument is the number of rounds

%modern
%allow-weak-references
%disable-all-warnings

our string got = "";
our Mutex m();
our auto g;

class D {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        got += "~" + n + " ";
        throw "D" + n;
    }

    int val() {
        return 1;
    }
}

class E {
}

class M {
    public {
        auto d;
    }

    D get() {
        return new D("v");
    }

    static D make() {
        return new D("v");
    }
}

sub out(string s) {
    got += s + " ";
}

D sub mk() {
    return new D("v");
}

D sub mkn(string n) {
    return new D(n);
}

# statements whose exception did not leave the block in the ir, jit and tiered modes: a store to a local variable, and a
# call of a closure whose result is not used
sub assign_late() {
    auto x = new D("v");
    x = 1;
    on_exit out("late");
    out("after");
}

sub assign_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    x = 1;
}

sub assign_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    x = 1;
    out("after");
}

sub assign_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        x = 1;
    }
    out("after");
}

sub assign_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        x = 1;
        on_exit out("late");
        out("next");
    }
}

sub assign_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        x = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_typed_late() {
    *D x = new D("v");
    x = NOTHING;
    on_exit out("late");
    out("after");
}

sub assign_typed_lock() {
    m.lock();
    on_exit m.unlock();
    *D x = new D("v");
    x = NOTHING;
}

sub assign_typed_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    *D x = new D("v");
    x = NOTHING;
    out("after");
}

sub assign_typed_block() {
    m.lock();
    on_exit m.unlock();
    *D x = new D("v");
    {
        on_exit out("inner");
        x = NOTHING;
    }
    out("after");
}

sub assign_typed_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        *D x = new D("v");
        x = NOTHING;
        on_exit out("late");
        out("next");
    }
}

sub assign_typed_try() {
    m.lock();
    on_exit m.unlock();
    try {
        *D x = new D("v");
        on_error out("error");
        x = NOTHING;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_new_late() {
    auto x = new D("v");
    x = new E();
    on_exit out("late");
    out("after");
}

sub assign_new_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    x = new E();
}

sub assign_new_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    x = new E();
    out("after");
}

sub assign_new_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        x = new E();
    }
    out("after");
}

sub assign_new_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        x = new E();
        on_exit out("late");
        out("next");
    }
}

sub assign_new_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        x = new E();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_handler_late() {
    auto x = new D("v");
    on_success { x = 2; }
    x = 1;
    on_exit out("late");
    out("after");
}

sub assign_handler_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    on_success { x = 2; }
    x = 1;
}

sub assign_handler_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    on_success { x = 2; }
    x = 1;
    out("after");
}

sub assign_handler_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    on_success { x = 2; }
    {
        on_exit out("inner");
        x = 1;
    }
    out("after");
}

sub assign_handler_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        on_success { x = 2; }
        x = 1;
        on_exit out("late");
        out("next");
    }
}

sub assign_handler_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_success { x = 2; }
        on_error out("error");
        x = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_hash_value_late() {
    hash<auto> x = {"a": new D("v")};
    x = {};
    on_exit out("late");
    out("after");
}

sub assign_hash_value_lock() {
    m.lock();
    on_exit m.unlock();
    hash<auto> x = {"a": new D("v")};
    x = {};
}

sub assign_hash_value_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    hash<auto> x = {"a": new D("v")};
    x = {};
    out("after");
}

sub assign_hash_value_block() {
    m.lock();
    on_exit m.unlock();
    hash<auto> x = {"a": new D("v")};
    {
        on_exit out("inner");
        x = {};
    }
    out("after");
}

sub assign_hash_value_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        hash<auto> x = {"a": new D("v")};
        x = {};
        on_exit out("late");
        out("next");
    }
}

sub assign_hash_value_try() {
    m.lock();
    on_exit m.unlock();
    try {
        hash<auto> x = {"a": new D("v")};
        on_error out("error");
        x = {};
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_list_value_late() {
    list<auto> x = (new D("v"),);
    x = ();
    on_exit out("late");
    out("after");
}

sub assign_list_value_lock() {
    m.lock();
    on_exit m.unlock();
    list<auto> x = (new D("v"),);
    x = ();
}

sub assign_list_value_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    list<auto> x = (new D("v"),);
    x = ();
    out("after");
}

sub assign_list_value_block() {
    m.lock();
    on_exit m.unlock();
    list<auto> x = (new D("v"),);
    {
        on_exit out("inner");
        x = ();
    }
    out("after");
}

sub assign_list_value_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        list<auto> x = (new D("v"),);
        x = ();
        on_exit out("late");
        out("next");
    }
}

sub assign_list_value_try() {
    m.lock();
    on_exit m.unlock();
    try {
        list<auto> x = (new D("v"),);
        on_error out("error");
        x = ();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_closure_late() {
    code c = auto sub () { return new D("v"); };
    c();
    on_exit out("late");
    out("after");
}

sub call_closure_lock() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub () { return new D("v"); };
    c();
}

sub call_closure_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = auto sub () { return new D("v"); };
    c();
    out("after");
}

sub call_closure_block() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub () { return new D("v"); };
    {
        on_exit out("inner");
        c();
    }
    out("after");
}

sub call_closure_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = auto sub () { return new D("v"); };
        c();
        on_exit out("late");
        out("next");
    }
}

sub call_closure_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = auto sub () { return new D("v"); };
        on_error out("error");
        c();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_closure_arg_late() {
    code c = auto sub (int i) { return new D("v"); };
    c(1);
    on_exit out("late");
    out("after");
}

sub call_closure_arg_lock() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (int i) { return new D("v"); };
    c(1);
}

sub call_closure_arg_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = auto sub (int i) { return new D("v"); };
    c(1);
    out("after");
}

sub call_closure_arg_block() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (int i) { return new D("v"); };
    {
        on_exit out("inner");
        c(1);
    }
    out("after");
}

sub call_closure_arg_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = auto sub (int i) { return new D("v"); };
        c(1);
        on_exit out("late");
        out("next");
    }
}

sub call_closure_arg_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = auto sub (int i) { return new D("v"); };
        on_error out("error");
        c(1);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_closure_args_late() {
    code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
    c(1, 2, 3, 4);
    on_exit out("late");
    out("after");
}

sub call_closure_args_lock() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
    c(1, 2, 3, 4);
}

sub call_closure_args_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
    c(1, 2, 3, 4);
    out("after");
}

sub call_closure_args_block() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
    {
        on_exit out("inner");
        c(1, 2, 3, 4);
    }
    out("after");
}

sub call_closure_args_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
        c(1, 2, 3, 4);
        on_exit out("late");
        out("next");
    }
}

sub call_closure_args_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = auto sub (int i, int j, int k, int n) { return new D("v"); };
        on_error out("error");
        c(1, 2, 3, 4);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_closure_captured_late() {
    int z = 1;
    code c = auto sub () { ++z; return new D("v"); };
    c();
    on_exit out("late");
    out("after");
}

sub call_closure_captured_lock() {
    m.lock();
    on_exit m.unlock();
    int z = 1;
    code c = auto sub () { ++z; return new D("v"); };
    c();
}

sub call_closure_captured_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    int z = 1;
    code c = auto sub () { ++z; return new D("v"); };
    c();
    out("after");
}

sub call_closure_captured_block() {
    m.lock();
    on_exit m.unlock();
    int z = 1;
    code c = auto sub () { ++z; return new D("v"); };
    {
        on_exit out("inner");
        c();
    }
    out("after");
}

sub call_closure_captured_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        int z = 1;
        code c = auto sub () { ++z; return new D("v"); };
        c();
        on_exit out("late");
        out("next");
    }
}

sub call_closure_captured_try() {
    m.lock();
    on_exit m.unlock();
    try {
        int z = 1;
        code c = auto sub () { ++z; return new D("v"); };
        on_error out("error");
        c();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_ref_late() {
    code c = \mk();
    c();
    on_exit out("late");
    out("after");
}

sub call_ref_lock() {
    m.lock();
    on_exit m.unlock();
    code c = \mk();
    c();
}

sub call_ref_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = \mk();
    c();
    out("after");
}

sub call_ref_block() {
    m.lock();
    on_exit m.unlock();
    code c = \mk();
    {
        on_exit out("inner");
        c();
    }
    out("after");
}

sub call_ref_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = \mk();
        c();
        on_exit out("late");
        out("next");
    }
}

sub call_ref_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = \mk();
        on_error out("error");
        c();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_ref_arg_late() {
    code c = \mkn();
    c("v");
    on_exit out("late");
    out("after");
}

sub call_ref_arg_lock() {
    m.lock();
    on_exit m.unlock();
    code c = \mkn();
    c("v");
}

sub call_ref_arg_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = \mkn();
    c("v");
    out("after");
}

sub call_ref_arg_block() {
    m.lock();
    on_exit m.unlock();
    code c = \mkn();
    {
        on_exit out("inner");
        c("v");
    }
    out("after");
}

sub call_ref_arg_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = \mkn();
        c("v");
        on_exit out("late");
        out("next");
    }
}

sub call_ref_arg_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = \mkn();
        on_error out("error");
        c("v");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_ref_method_late() {
    M o();
    code c = \o.get();
    c();
    on_exit out("late");
    out("after");
}

sub call_ref_method_lock() {
    m.lock();
    on_exit m.unlock();
    M o();
    code c = \o.get();
    c();
}

sub call_ref_method_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    M o();
    code c = \o.get();
    c();
    out("after");
}

sub call_ref_method_block() {
    m.lock();
    on_exit m.unlock();
    M o();
    code c = \o.get();
    {
        on_exit out("inner");
        c();
    }
    out("after");
}

sub call_ref_method_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        M o();
        code c = \o.get();
        c();
        on_exit out("late");
        out("next");
    }
}

sub call_ref_method_try() {
    m.lock();
    on_exit m.unlock();
    try {
        M o();
        code c = \o.get();
        on_error out("error");
        c();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_ref_static_late() {
    code c = \M::make();
    c();
    on_exit out("late");
    out("after");
}

sub call_ref_static_lock() {
    m.lock();
    on_exit m.unlock();
    code c = \M::make();
    c();
}

sub call_ref_static_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = \M::make();
    c();
    out("after");
}

sub call_ref_static_block() {
    m.lock();
    on_exit m.unlock();
    code c = \M::make();
    {
        on_exit out("inner");
        c();
    }
    out("after");
}

sub call_ref_static_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = \M::make();
        c();
        on_exit out("late");
        out("next");
    }
}

sub call_ref_static_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = \M::make();
        on_error out("error");
        c();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

# other statements that release a value
sub assign_captured_late() {
    auto x = new D("v");
    code k = sub () { auto zz = x; };
    x = 1;
    on_exit out("late");
    out("after");
}

sub assign_captured_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    code k = sub () { auto zz = x; };
    x = 1;
}

sub assign_captured_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    code k = sub () { auto zz = x; };
    x = 1;
    out("after");
}

sub assign_captured_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    code k = sub () { auto zz = x; };
    {
        on_exit out("inner");
        x = 1;
    }
    out("after");
}

sub assign_captured_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        code k = sub () { auto zz = x; };
        x = 1;
        on_exit out("late");
        out("next");
    }
}

sub assign_captured_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        code k = sub () { auto zz = x; };
        on_error out("error");
        x = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_ref_late() {
    auto x = new D("v");
    reference<auto> r = \x;
    r = 1;
    on_exit out("late");
    out("after");
}

sub assign_ref_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    reference<auto> r = \x;
    r = 1;
}

sub assign_ref_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    reference<auto> r = \x;
    r = 1;
    out("after");
}

sub assign_ref_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    reference<auto> r = \x;
    {
        on_exit out("inner");
        r = 1;
    }
    out("after");
}

sub assign_ref_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        reference<auto> r = \x;
        r = 1;
        on_exit out("late");
        out("next");
    }
}

sub assign_ref_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        reference<auto> r = \x;
        on_error out("error");
        r = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub assign_op_late() {
    auto x = new D("v");
    x += 1;
    on_exit out("late");
    out("after");
}

sub assign_op_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    x += 1;
}

sub assign_op_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    x += 1;
    out("after");
}

sub assign_op_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        x += 1;
    }
    out("after");
}

sub assign_op_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        x += 1;
        on_exit out("late");
        out("next");
    }
}

sub assign_op_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        x += 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub incr_late() {
    auto x = new D("v");
    x++;
    on_exit out("late");
    out("after");
}

sub incr_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    x++;
}

sub incr_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    x++;
    out("after");
}

sub incr_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        x++;
    }
    out("after");
}

sub incr_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        x++;
        on_exit out("late");
        out("next");
    }
}

sub incr_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        x++;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub weak_late() {
    auto x = new D("v");
    hash<auto> o = {};
    x := o;
    on_exit out("late");
    out("after");
}

sub weak_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    hash<auto> o = {};
    x := o;
}

sub weak_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    hash<auto> o = {};
    x := o;
    out("after");
}

sub weak_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    hash<auto> o = {};
    {
        on_exit out("inner");
        x := o;
    }
    out("after");
}

sub weak_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        hash<auto> o = {};
        x := o;
        on_exit out("late");
        out("next");
    }
}

sub weak_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        hash<auto> o = {};
        on_error out("error");
        x := o;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub element_late() {
    hash<auto> h = {"a": new D("v")};
    h.a = 1;
    on_exit out("late");
    out("after");
}

sub element_lock() {
    m.lock();
    on_exit m.unlock();
    hash<auto> h = {"a": new D("v")};
    h.a = 1;
}

sub element_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    hash<auto> h = {"a": new D("v")};
    h.a = 1;
    out("after");
}

sub element_block() {
    m.lock();
    on_exit m.unlock();
    hash<auto> h = {"a": new D("v")};
    {
        on_exit out("inner");
        h.a = 1;
    }
    out("after");
}

sub element_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        hash<auto> h = {"a": new D("v")};
        h.a = 1;
        on_exit out("late");
        out("next");
    }
}

sub element_try() {
    m.lock();
    on_exit m.unlock();
    try {
        hash<auto> h = {"a": new D("v")};
        on_error out("error");
        h.a = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub element_list_late() {
    list<auto> l = (new D("v"), 1);
    l[0] = 1;
    on_exit out("late");
    out("after");
}

sub element_list_lock() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (new D("v"), 1);
    l[0] = 1;
}

sub element_list_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    list<auto> l = (new D("v"), 1);
    l[0] = 1;
    out("after");
}

sub element_list_block() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (new D("v"), 1);
    {
        on_exit out("inner");
        l[0] = 1;
    }
    out("after");
}

sub element_list_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        list<auto> l = (new D("v"), 1);
        l[0] = 1;
        on_exit out("late");
        out("next");
    }
}

sub element_list_try() {
    m.lock();
    on_exit m.unlock();
    try {
        list<auto> l = (new D("v"), 1);
        on_error out("error");
        l[0] = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub member_late() {
    M o();
    o.d = new D("v");
    o.d = 1;
    on_exit out("late");
    out("after");
}

sub member_lock() {
    m.lock();
    on_exit m.unlock();
    M o();
    o.d = new D("v");
    o.d = 1;
}

sub member_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    M o();
    o.d = new D("v");
    o.d = 1;
    out("after");
}

sub member_block() {
    m.lock();
    on_exit m.unlock();
    M o();
    o.d = new D("v");
    {
        on_exit out("inner");
        o.d = 1;
    }
    out("after");
}

sub member_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        M o();
        o.d = new D("v");
        o.d = 1;
        on_exit out("late");
        out("next");
    }
}

sub member_try() {
    m.lock();
    on_exit m.unlock();
    try {
        M o();
        o.d = new D("v");
        on_error out("error");
        o.d = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub global_late() {
    g = new D("v");
    g = 1;
    on_exit out("late");
    out("after");
}

sub global_lock() {
    m.lock();
    on_exit m.unlock();
    g = new D("v");
    g = 1;
}

sub global_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    g = new D("v");
    g = 1;
    out("after");
}

sub global_block() {
    m.lock();
    on_exit m.unlock();
    g = new D("v");
    {
        on_exit out("inner");
        g = 1;
    }
    out("after");
}

sub global_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        g = new D("v");
        g = 1;
        on_exit out("late");
        out("next");
    }
}

sub global_try() {
    m.lock();
    on_exit m.unlock();
    try {
        g = new D("v");
        on_error out("error");
        g = 1;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub del_late() {
    auto x = new D("v");
    delete x;
    on_exit out("late");
    out("after");
}

sub del_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    delete x;
}

sub del_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    delete x;
    out("after");
}

sub del_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        delete x;
    }
    out("after");
}

sub del_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        delete x;
        on_exit out("late");
        out("next");
    }
}

sub del_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        delete x;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub rem_late() {
    auto x = new D("v");
    remove x;
    on_exit out("late");
    out("after");
}

sub rem_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    remove x;
}

sub rem_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    remove x;
    out("after");
}

sub rem_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    {
        on_exit out("inner");
        remove x;
    }
    out("after");
}

sub rem_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        remove x;
        on_exit out("late");
        out("next");
    }
}

sub rem_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        on_error out("error");
        remove x;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub splice2_late() {
    list<auto> l = (new D("v"), 1);
    splice l, 0, 1, 5;
    on_exit out("late");
    out("after");
}

sub splice2_lock() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (new D("v"), 1);
    splice l, 0, 1, 5;
}

sub splice2_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    list<auto> l = (new D("v"), 1);
    splice l, 0, 1, 5;
    out("after");
}

sub splice2_block() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (new D("v"), 1);
    {
        on_exit out("inner");
        splice l, 0, 1, 5;
    }
    out("after");
}

sub splice2_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        list<auto> l = (new D("v"), 1);
        splice l, 0, 1, 5;
        on_exit out("late");
        out("next");
    }
}

sub splice2_try() {
    m.lock();
    on_exit m.unlock();
    try {
        list<auto> l = (new D("v"), 1);
        on_error out("error");
        splice l, 0, 1, 5;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub pop1_late() {
    list<auto> l = (1, new D("v"));
    pop l;
    on_exit out("late");
    out("after");
}

sub pop1_lock() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (1, new D("v"));
    pop l;
}

sub pop1_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    list<auto> l = (1, new D("v"));
    pop l;
    out("after");
}

sub pop1_block() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = (1, new D("v"));
    {
        on_exit out("inner");
        pop l;
    }
    out("after");
}

sub pop1_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        list<auto> l = (1, new D("v"));
        pop l;
        on_exit out("late");
        out("next");
    }
}

sub pop1_try() {
    m.lock();
    on_exit m.unlock();
    try {
        list<auto> l = (1, new D("v"));
        on_error out("error");
        pop l;
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_late() {
    mk();
    on_exit out("late");
    out("after");
}

sub call_lock() {
    m.lock();
    on_exit m.unlock();
    mk();
}

sub call_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    mk();
    out("after");
}

sub call_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        mk();
    }
    out("after");
}

sub call_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        mk();
        on_exit out("late");
        out("next");
    }
}

sub call_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        mk();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_closure_param_late() {
    code c = auto sub (auto a) { return 1; };
    c(new D("v"));
    on_exit out("late");
    out("after");
}

sub call_closure_param_lock() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (auto a) { return 1; };
    c(new D("v"));
}

sub call_closure_param_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    code c = auto sub (auto a) { return 1; };
    c(new D("v"));
    out("after");
}

sub call_closure_param_block() {
    m.lock();
    on_exit m.unlock();
    code c = auto sub (auto a) { return 1; };
    {
        on_exit out("inner");
        c(new D("v"));
    }
    out("after");
}

sub call_closure_param_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        code c = auto sub (auto a) { return 1; };
        c(new D("v"));
        on_exit out("late");
        out("next");
    }
}

sub call_closure_param_try() {
    m.lock();
    on_exit m.unlock();
    try {
        code c = auto sub (auto a) { return 1; };
        on_error out("error");
        c(new D("v"));
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_method_late() {
    M o();
    o.get();
    on_exit out("late");
    out("after");
}

sub call_method_lock() {
    m.lock();
    on_exit m.unlock();
    M o();
    o.get();
}

sub call_method_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    M o();
    o.get();
    out("after");
}

sub call_method_block() {
    m.lock();
    on_exit m.unlock();
    M o();
    {
        on_exit out("inner");
        o.get();
    }
    out("after");
}

sub call_method_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        M o();
        o.get();
        on_exit out("late");
        out("next");
    }
}

sub call_method_try() {
    m.lock();
    on_exit m.unlock();
    try {
        M o();
        on_error out("error");
        o.get();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub call_static_late() {
    M::make();
    on_exit out("late");
    out("after");
}

sub call_static_lock() {
    m.lock();
    on_exit m.unlock();
    M::make();
}

sub call_static_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    M::make();
    out("after");
}

sub call_static_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        M::make();
    }
    out("after");
}

sub call_static_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        M::make();
        on_exit out("late");
        out("next");
    }
}

sub call_static_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        M::make();
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub new_unused_late() {
    new D("v");
    on_exit out("late");
    out("after");
}

sub new_unused_lock() {
    m.lock();
    on_exit m.unlock();
    new D("v");
}

sub new_unused_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    new D("v");
    out("after");
}

sub new_unused_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        new D("v");
    }
    out("after");
}

sub new_unused_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        new D("v");
        on_exit out("late");
        out("next");
    }
}

sub new_unused_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        new D("v");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub for_iter_late() {
    auto x = new D("v");
    int i = 0;
    for (; i < 2; x = ++i) { out("b"); }
    on_exit out("late");
    out("after");
}

sub for_iter_lock() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    int i = 0;
    for (; i < 2; x = ++i) { out("b"); }
}

sub for_iter_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    auto x = new D("v");
    int i = 0;
    for (; i < 2; x = ++i) { out("b"); }
    out("after");
}

sub for_iter_block() {
    m.lock();
    on_exit m.unlock();
    auto x = new D("v");
    int i = 0;
    {
        on_exit out("inner");
        for (; i < 2; x = ++i) { out("b"); }
    }
    out("after");
}

sub for_iter_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        auto x = new D("v");
        int i = 0;
        for (; i < 2; x = ++i) { out("b"); }
        on_exit out("late");
        out("next");
    }
}

sub for_iter_try() {
    m.lock();
    on_exit m.unlock();
    try {
        auto x = new D("v");
        int i = 0;
        on_error out("error");
        for (; i < 2; x = ++i) { out("b"); }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub foreach_var_late() {
    list<auto> l = map mk(), (1, 2);
    foreach auto e in (l) { l = (); e = 1; out("b"); }
    on_exit out("late");
    out("after");
}

sub foreach_var_lock() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = map mk(), (1, 2);
    foreach auto e in (l) { l = (); e = 1; out("b"); }
}

sub foreach_var_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    list<auto> l = map mk(), (1, 2);
    foreach auto e in (l) { l = (); e = 1; out("b"); }
    out("after");
}

sub foreach_var_block() {
    m.lock();
    on_exit m.unlock();
    list<auto> l = map mk(), (1, 2);
    {
        on_exit out("inner");
        foreach auto e in (l) { l = (); e = 1; out("b"); }
    }
    out("after");
}

sub foreach_var_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        list<auto> l = map mk(), (1, 2);
        foreach auto e in (l) { l = (); e = 1; out("b"); }
        on_exit out("late");
        out("next");
    }
}

sub foreach_var_try() {
    m.lock();
    on_exit m.unlock();
    try {
        list<auto> l = map mk(), (1, 2);
        on_error out("error");
        foreach auto e in (l) { l = (); e = 1; out("b"); }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

sub block_local_late() {
    { auto y = new D("v"); }
    on_exit out("late");
    out("after");
}

sub block_local_lock() {
    m.lock();
    on_exit m.unlock();
    { auto y = new D("v"); }
}

sub block_local_all() {
    on_exit out("exit");
    on_error out("error");
    on_success out("success");
    { auto y = new D("v"); }
    out("after");
}

sub block_local_block() {
    m.lock();
    on_exit m.unlock();
    {
        on_exit out("inner");
        { auto y = new D("v"); }
    }
    out("after");
}

sub block_local_loop() {
    m.lock();
    on_exit m.unlock();
    for (int q = 0; q < 2; ++q) {
        { auto y = new D("v"); }
        on_exit out("late");
        out("next");
    }
}

sub block_local_try() {
    m.lock();
    on_exit m.unlock();
    try {
        on_error out("error");
        { auto y = new D("v"); }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out("end");
}

hash<string, code> forms = {
    "assign_late": \assign_late(),
    "assign_lock": \assign_lock(),
    "assign_all": \assign_all(),
    "assign_block": \assign_block(),
    "assign_loop": \assign_loop(),
    "assign_try": \assign_try(),
    "assign_typed_late": \assign_typed_late(),
    "assign_typed_lock": \assign_typed_lock(),
    "assign_typed_all": \assign_typed_all(),
    "assign_typed_block": \assign_typed_block(),
    "assign_typed_loop": \assign_typed_loop(),
    "assign_typed_try": \assign_typed_try(),
    "assign_new_late": \assign_new_late(),
    "assign_new_lock": \assign_new_lock(),
    "assign_new_all": \assign_new_all(),
    "assign_new_block": \assign_new_block(),
    "assign_new_loop": \assign_new_loop(),
    "assign_new_try": \assign_new_try(),
    "assign_handler_late": \assign_handler_late(),
    "assign_handler_lock": \assign_handler_lock(),
    "assign_handler_all": \assign_handler_all(),
    "assign_handler_block": \assign_handler_block(),
    "assign_handler_loop": \assign_handler_loop(),
    "assign_handler_try": \assign_handler_try(),
    "assign_hash_value_late": \assign_hash_value_late(),
    "assign_hash_value_lock": \assign_hash_value_lock(),
    "assign_hash_value_all": \assign_hash_value_all(),
    "assign_hash_value_block": \assign_hash_value_block(),
    "assign_hash_value_loop": \assign_hash_value_loop(),
    "assign_hash_value_try": \assign_hash_value_try(),
    "assign_list_value_late": \assign_list_value_late(),
    "assign_list_value_lock": \assign_list_value_lock(),
    "assign_list_value_all": \assign_list_value_all(),
    "assign_list_value_block": \assign_list_value_block(),
    "assign_list_value_loop": \assign_list_value_loop(),
    "assign_list_value_try": \assign_list_value_try(),
    "call_closure_late": \call_closure_late(),
    "call_closure_lock": \call_closure_lock(),
    "call_closure_all": \call_closure_all(),
    "call_closure_block": \call_closure_block(),
    "call_closure_loop": \call_closure_loop(),
    "call_closure_try": \call_closure_try(),
    "call_closure_arg_late": \call_closure_arg_late(),
    "call_closure_arg_lock": \call_closure_arg_lock(),
    "call_closure_arg_all": \call_closure_arg_all(),
    "call_closure_arg_block": \call_closure_arg_block(),
    "call_closure_arg_loop": \call_closure_arg_loop(),
    "call_closure_arg_try": \call_closure_arg_try(),
    "call_closure_args_late": \call_closure_args_late(),
    "call_closure_args_lock": \call_closure_args_lock(),
    "call_closure_args_all": \call_closure_args_all(),
    "call_closure_args_block": \call_closure_args_block(),
    "call_closure_args_loop": \call_closure_args_loop(),
    "call_closure_args_try": \call_closure_args_try(),
    "call_closure_captured_late": \call_closure_captured_late(),
    "call_closure_captured_lock": \call_closure_captured_lock(),
    "call_closure_captured_all": \call_closure_captured_all(),
    "call_closure_captured_block": \call_closure_captured_block(),
    "call_closure_captured_loop": \call_closure_captured_loop(),
    "call_closure_captured_try": \call_closure_captured_try(),
    "call_ref_late": \call_ref_late(),
    "call_ref_lock": \call_ref_lock(),
    "call_ref_all": \call_ref_all(),
    "call_ref_block": \call_ref_block(),
    "call_ref_loop": \call_ref_loop(),
    "call_ref_try": \call_ref_try(),
    "call_ref_arg_late": \call_ref_arg_late(),
    "call_ref_arg_lock": \call_ref_arg_lock(),
    "call_ref_arg_all": \call_ref_arg_all(),
    "call_ref_arg_block": \call_ref_arg_block(),
    "call_ref_arg_loop": \call_ref_arg_loop(),
    "call_ref_arg_try": \call_ref_arg_try(),
    "call_ref_method_late": \call_ref_method_late(),
    "call_ref_method_lock": \call_ref_method_lock(),
    "call_ref_method_all": \call_ref_method_all(),
    "call_ref_method_block": \call_ref_method_block(),
    "call_ref_method_loop": \call_ref_method_loop(),
    "call_ref_method_try": \call_ref_method_try(),
    "call_ref_static_late": \call_ref_static_late(),
    "call_ref_static_lock": \call_ref_static_lock(),
    "call_ref_static_all": \call_ref_static_all(),
    "call_ref_static_block": \call_ref_static_block(),
    "call_ref_static_loop": \call_ref_static_loop(),
    "call_ref_static_try": \call_ref_static_try(),
    "assign_captured_late": \assign_captured_late(),
    "assign_captured_lock": \assign_captured_lock(),
    "assign_captured_all": \assign_captured_all(),
    "assign_captured_block": \assign_captured_block(),
    "assign_captured_loop": \assign_captured_loop(),
    "assign_captured_try": \assign_captured_try(),
    "assign_ref_late": \assign_ref_late(),
    "assign_ref_lock": \assign_ref_lock(),
    "assign_ref_all": \assign_ref_all(),
    "assign_ref_block": \assign_ref_block(),
    "assign_ref_loop": \assign_ref_loop(),
    "assign_ref_try": \assign_ref_try(),
    "assign_op_late": \assign_op_late(),
    "assign_op_lock": \assign_op_lock(),
    "assign_op_all": \assign_op_all(),
    "assign_op_block": \assign_op_block(),
    "assign_op_loop": \assign_op_loop(),
    "assign_op_try": \assign_op_try(),
    "incr_late": \incr_late(),
    "incr_lock": \incr_lock(),
    "incr_all": \incr_all(),
    "incr_block": \incr_block(),
    "incr_loop": \incr_loop(),
    "incr_try": \incr_try(),
    "weak_late": \weak_late(),
    "weak_lock": \weak_lock(),
    "weak_all": \weak_all(),
    "weak_block": \weak_block(),
    "weak_loop": \weak_loop(),
    "weak_try": \weak_try(),
    "element_late": \element_late(),
    "element_lock": \element_lock(),
    "element_all": \element_all(),
    "element_block": \element_block(),
    "element_loop": \element_loop(),
    "element_try": \element_try(),
    "element_list_late": \element_list_late(),
    "element_list_lock": \element_list_lock(),
    "element_list_all": \element_list_all(),
    "element_list_block": \element_list_block(),
    "element_list_loop": \element_list_loop(),
    "element_list_try": \element_list_try(),
    "member_late": \member_late(),
    "member_lock": \member_lock(),
    "member_all": \member_all(),
    "member_block": \member_block(),
    "member_loop": \member_loop(),
    "member_try": \member_try(),
    "global_late": \global_late(),
    "global_lock": \global_lock(),
    "global_all": \global_all(),
    "global_block": \global_block(),
    "global_loop": \global_loop(),
    "global_try": \global_try(),
    "del_late": \del_late(),
    "del_lock": \del_lock(),
    "del_all": \del_all(),
    "del_block": \del_block(),
    "del_loop": \del_loop(),
    "del_try": \del_try(),
    "rem_late": \rem_late(),
    "rem_lock": \rem_lock(),
    "rem_all": \rem_all(),
    "rem_block": \rem_block(),
    "rem_loop": \rem_loop(),
    "rem_try": \rem_try(),
    "splice2_late": \splice2_late(),
    "splice2_lock": \splice2_lock(),
    "splice2_all": \splice2_all(),
    "splice2_block": \splice2_block(),
    "splice2_loop": \splice2_loop(),
    "splice2_try": \splice2_try(),
    "pop1_late": \pop1_late(),
    "pop1_lock": \pop1_lock(),
    "pop1_all": \pop1_all(),
    "pop1_block": \pop1_block(),
    "pop1_loop": \pop1_loop(),
    "pop1_try": \pop1_try(),
    "call_late": \call_late(),
    "call_lock": \call_lock(),
    "call_all": \call_all(),
    "call_block": \call_block(),
    "call_loop": \call_loop(),
    "call_try": \call_try(),
    "call_closure_param_late": \call_closure_param_late(),
    "call_closure_param_lock": \call_closure_param_lock(),
    "call_closure_param_all": \call_closure_param_all(),
    "call_closure_param_block": \call_closure_param_block(),
    "call_closure_param_loop": \call_closure_param_loop(),
    "call_closure_param_try": \call_closure_param_try(),
    "call_method_late": \call_method_late(),
    "call_method_lock": \call_method_lock(),
    "call_method_all": \call_method_all(),
    "call_method_block": \call_method_block(),
    "call_method_loop": \call_method_loop(),
    "call_method_try": \call_method_try(),
    "call_static_late": \call_static_late(),
    "call_static_lock": \call_static_lock(),
    "call_static_all": \call_static_all(),
    "call_static_block": \call_static_block(),
    "call_static_loop": \call_static_loop(),
    "call_static_try": \call_static_try(),
    "new_unused_late": \new_unused_late(),
    "new_unused_lock": \new_unused_lock(),
    "new_unused_all": \new_unused_all(),
    "new_unused_block": \new_unused_block(),
    "new_unused_loop": \new_unused_loop(),
    "new_unused_try": \new_unused_try(),
    "for_iter_late": \for_iter_late(),
    "for_iter_lock": \for_iter_lock(),
    "for_iter_all": \for_iter_all(),
    "for_iter_block": \for_iter_block(),
    "for_iter_loop": \for_iter_loop(),
    "for_iter_try": \for_iter_try(),
    "foreach_var_late": \foreach_var_late(),
    "foreach_var_lock": \foreach_var_lock(),
    "foreach_var_all": \foreach_var_all(),
    "foreach_var_block": \foreach_var_block(),
    "foreach_var_loop": \foreach_var_loop(),
    "foreach_var_try": \foreach_var_try(),
    "block_local_late": \block_local_late(),
    "block_local_lock": \block_local_lock(),
    "block_local_all": \block_local_all(),
    "block_local_block": \block_local_block(),
    "block_local_loop": \block_local_loop(),
    "block_local_try": \block_local_try(),
};

int rounds = (ARGV[0] ?? "1").toInt();
for (int r = 0; r < rounds; ++r) {
    foreach hash<auto> i in (forms.pairIterator()) {
        got = "";
        string e = "";
        code c = i.value;
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            *hash<ExceptionInfo> x = ex;
            while (x) {
                e += "!" + x.err;
                x = x.next;
            }
        }
        # the lock that a handler gives back
        string lock = m.trylock() ? "held" : "free";
        m.unlock();
        printf("%s: %s%s, %s\n", i.key, got, e, lock);
        try {
            g = 1;
        } catch () {
        }
    }
}
