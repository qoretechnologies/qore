# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

%modern
#! prints the result of the call, or the error code of its exception
sub row(string n, code c) {
    auto v;
    try {
        v = c();
    } catch (hash<ExceptionInfo> ex) {
        v = ex.err;
    }
    printf("%s: %y\n", n, v);
}

# each row is a call of caller.qc
int sub main() {
    row("s_priv s static", auto sub () { return X::st_s_priv_s("u:1"); });
    row("s_priv s object", auto sub () { return (new X()).in_s_priv_s("u:1"); });
    row("s_priv s closure", auto sub () { return X::cl_s_priv_s("u:1"); });
    row("s_priv s return", auto sub () { return (new X()).re_s_priv_s("u:1"); });
    row("s_priv s function", auto sub () { return fn_s_priv_s("u:1"); });
    row("s_internal s static", auto sub () { return X::st_s_internal_s("u:1"); });
    row("s_internal s object", auto sub () { return (new X()).in_s_internal_s("u:1"); });
    row("s_internal s closure", auto sub () { return X::cl_s_internal_s("u:1"); });
    row("s_internal s return", auto sub () { return (new X()).re_s_internal_s("u:1"); });
    row("s_internal s function", auto sub () { return fn_s_internal_s("u:1"); });
    row("s_nested s static", auto sub () { return X::st_s_nested_s("u:1"); });
    row("s_nested s object", auto sub () { return (new X()).in_s_nested_s("u:1"); });
    row("s_nested s closure", auto sub () { return X::cl_s_nested_s("u:1"); });
    row("s_nested s return", auto sub () { return (new X()).re_s_nested_s("u:1"); });
    row("s_nested s function", auto sub () { return fn_s_nested_s("u:1"); });
    row("s_newown s static", auto sub () { return X::st_s_newown_s("u:1"); });
    row("s_newown s object", auto sub () { return (new X()).in_s_newown_s("u:1"); });
    row("s_newown s closure", auto sub () { return X::cl_s_newown_s("u:1"); });
    row("s_newown s return", auto sub () { return (new X()).re_s_newown_s("u:1"); });
    row("s_newown s function", auto sub () { return fn_s_newown_s("u:1"); });
    row("s_newown i static", auto sub () { return X::st_s_newown_i(5); });
    row("s_newown i object", auto sub () { return (new X()).in_s_newown_i(5); });
    row("s_newown i closure", auto sub () { return X::cl_s_newown_i(5); });
    row("s_newown i return", auto sub () { return (new X()).re_s_newown_i(5); });
    row("s_newown i function", auto sub () { return fn_s_newown_i(5); });
    row("s_member F static", auto sub () { return X::st_s_member_F(new F(1)); });
    row("s_member F object", auto sub () { return (new X()).in_s_member_F(new F(1)); });
    row("s_member F closure", auto sub () { return X::cl_s_member_F(new F(1)); });
    row("s_member F return", auto sub () { return (new X()).re_s_member_F(new F(1)); });
    row("s_member F function", auto sub () { return fn_s_member_F(new F(1)); });
    row("s_imember F static", auto sub () { return X::st_s_imember_F(new F(1)); });
    row("s_imember F object", auto sub () { return (new X()).in_s_imember_F(new F(1)); });
    row("s_imember F closure", auto sub () { return X::cl_s_imember_F(new F(1)); });
    row("s_imember F return", auto sub () { return (new X()).re_s_imember_F(new F(1)); });
    row("s_imember F function", auto sub () { return fn_s_imember_F(new F(1)); });
    row("s_method F static", auto sub () { return X::st_s_method_F(new F(1)); });
    row("s_method F object", auto sub () { return (new X()).in_s_method_F(new F(1)); });
    row("s_method F closure", auto sub () { return X::cl_s_method_F(new F(1)); });
    row("s_method F return", auto sub () { return (new X()).re_s_method_F(new F(1)); });
    row("s_method F function", auto sub () { return fn_s_method_F(new F(1)); });
    row("s_overload i static", auto sub () { return X::st_s_overload_i(5); });
    row("s_overload i object", auto sub () { return (new X()).in_s_overload_i(5); });
    row("s_overload i closure", auto sub () { return X::cl_s_overload_i(5); });
    row("s_overload i return", auto sub () { return (new X()).re_s_overload_i(5); });
    row("s_overload i function", auto sub () { return fn_s_overload_i(5); });
    row("s_overload s static", auto sub () { return X::st_s_overload_s("u:1"); });
    row("s_overload s object", auto sub () { return (new X()).in_s_overload_s("u:1"); });
    row("s_overload s closure", auto sub () { return X::cl_s_overload_s("u:1"); });
    row("s_overload s return", auto sub () { return (new X()).re_s_overload_s("u:1"); });
    row("s_overload s function", auto sub () { return fn_s_overload_s("u:1"); });
    row("s_loop l static", auto sub () { return X::st_s_loop_l(("a", "b")); });
    row("s_loop l object", auto sub () { return (new X()).in_s_loop_l(("a", "b")); });
    row("s_loop l closure", auto sub () { return X::cl_s_loop_l(("a", "b")); });
    row("s_loop l return", auto sub () { return (new X()).re_s_loop_l(("a", "b")); });
    row("s_loop l function", auto sub () { return fn_s_loop_l(("a", "b")); });
    row("s_closure s static", auto sub () { return X::st_s_closure_s("u:1"); });
    row("s_closure s object", auto sub () { return (new X()).in_s_closure_s("u:1"); });
    row("s_closure s closure", auto sub () { return X::cl_s_closure_s("u:1"); });
    row("s_closure s return", auto sub () { return (new X()).re_s_closure_s("u:1"); });
    row("s_closure s function", auto sub () { return fn_s_closure_s("u:1"); });
    row("s_handler s static", auto sub () { return X::st_s_handler_s("u:1"); });
    row("s_handler s object", auto sub () { return (new X()).in_s_handler_s("u:1"); });
    row("s_handler s closure", auto sub () { return X::cl_s_handler_s("u:1"); });
    row("s_handler s return", auto sub () { return (new X()).re_s_handler_s("u:1"); });
    row("s_handler s function", auto sub () { return fn_s_handler_s("u:1"); });
    row("x_member X static", auto sub () { return X::st_x_member_X(new X()); });
    row("x_member X object", auto sub () { return (new X()).in_x_member_X(new X()); });
    row("x_member X closure", auto sub () { return X::cl_x_member_X(new X()); });
    row("x_member X return", auto sub () { return (new X()).re_x_member_X(new X()); });
    row("x_member X function", auto sub () { return fn_x_member_X(new X()); });
    row("x_imember X static", auto sub () { return X::st_x_imember_X(new X()); });
    row("x_imember X object", auto sub () { return (new X()).in_x_imember_X(new X()); });
    row("x_imember X closure", auto sub () { return X::cl_x_imember_X(new X()); });
    row("x_imember X return", auto sub () { return (new X()).re_x_imember_X(new X()); });
    row("x_imember X function", auto sub () { return fn_x_imember_X(new X()); });
    row("x_method X static", auto sub () { return X::st_x_method_X(new X()); });
    row("x_method X object", auto sub () { return (new X()).in_x_method_X(new X()); });
    row("x_method X closure", auto sub () { return X::cl_x_method_X(new X()); });
    row("x_method X return", auto sub () { return (new X()).re_x_method_X(new X()); });
    row("x_method X function", auto sub () { return fn_x_method_X(new X()); });
    row("x_overload i static", auto sub () { return X::st_x_overload_i(5); });
    row("x_overload i object", auto sub () { return (new X()).in_x_overload_i(5); });
    row("x_overload i closure", auto sub () { return X::cl_x_overload_i(5); });
    row("x_overload i return", auto sub () { return (new X()).re_x_overload_i(5); });
    row("x_overload i function", auto sub () { return fn_x_overload_i(5); });
    row("x_overload s static", auto sub () { return X::st_x_overload_s("u:1"); });
    row("x_overload s object", auto sub () { return (new X()).in_x_overload_s("u:1"); });
    row("x_overload s closure", auto sub () { return X::cl_x_overload_s("u:1"); });
    row("x_overload s return", auto sub () { return (new X()).re_x_overload_s("u:1"); });
    row("x_overload s function", auto sub () { return fn_x_overload_s("u:1"); });
    row("x_write X static", auto sub () { return X::wr_st(new X()); });
    row("m_priv subclass", auto sub () { return (new C()).c_priv("u"); });
    row("m_imember subclass", auto sub () { return (new C()).c_imember(new C()); });
    row("m_xmember subclass", auto sub () { return (new C()).c_xmember(new C()); });
    row("s_tl static", auto sub () { return X::st_s_tl("u:1"); });
    row("s_tl object", auto sub () { return (new X()).in_s_tl("u:1"); });
    row("s_tl2 static", auto sub () { return X::st_s_tl2("u:1"); });
    row("s_tl2 object", auto sub () { return (new X()).in_s_tl2("u:1"); });
    row("s_tlover static", auto sub () { return X::st_s_tlover("u:1"); });
    row("s_tlover object", auto sub () { return (new X()).in_s_tlover("u:1"); });
    row("x_tlover static", auto sub () { return X::st_x_tlover("u:1"); });
    row("x_tlover object", auto sub () { return (new X()).in_x_tlover("u:1"); });
    row("g_own on argument", auto sub () { return X::gt_g_own(new G(1, 0), new G(1, 0)); });
    row("g_own on local", auto sub () { return (new X()).go_g_own(new G(1, 0)); });
    row("g_hid on argument", auto sub () { return X::gt_g_hid(new G(1, 0), "u"); });
    row("g_hid on local", auto sub () { return (new X()).go_g_hid("u"); });
    row("g_xmember on argument", auto sub () { return X::gt_g_xmember(new G(1, 0), new X()); });
    row("g_xmember on local", auto sub () { return (new X()).go_g_xmember(new X()); });
    row("g_xmethod on argument", auto sub () { return X::gt_g_xmethod(new G(1, 0), new X()); });
    row("g_xmethod on local", auto sub () { return (new X()).go_g_xmethod(new X()); });
    row("g_self on argument", auto sub () { return X::gt_g_self(new G(1, 0), new G(1, 0)); });
    row("g_self on local", auto sub () { return (new X()).go_g_self(new G(1, 0)); });
    row("constructor 1", auto sub () { return X::ct_1(new X()); });
    row("constructor 2", auto sub () { return X::ct_2(new G(1, 0)); });
    row("constructor 3", auto sub () { return X::ct_3(1); });
    row("s_f_member", auto sub () { return X::s_f_member(new X()); });
    row("s_f_imember", auto sub () { return X::s_f_imember(new X()); });
    row("s_f_method", auto sub () { return X::s_f_method(new X()); });
    row("s_f_closure", auto sub () { return X::s_f_closure(new X()); });
    row("i_f_member", auto sub () { return (new X()).i_f_member(new X()); });
    row("i_f_imember", auto sub () { return (new X()).i_f_imember(new X()); });
    row("i_f_method", auto sub () { return (new X()).i_f_method(new X()); });
    row("s_f_over", auto sub () { return X::s_f_over(5); });
    row("i_f_over", auto sub () { return (new X()).i_f_over(5); });
    row("s_f_int", auto sub () { return X::s_f_int(1, new X()); });
    row("i_f_int", auto sub () { return (new X()).i_f_int(1, new X()); });
    row("registered", auto sub () { return App::registered; });
    row("reference", auto sub () { return H::getCall().callp(); });
    row("build", auto sub () { return Rest::build(); });
    row("getTokenInfo", auto sub () { return Rest::token(); });
    row("auth in scope", auto sub () { return Rest::auth(7); });
    row("auth out of scope", auto sub () { return Rest::auth(8); });
    row("build from object", auto sub () { return (new Rest()).obuild(); });
    row("auth from object", auto sub () { return (new Rest()).oauth(); });
    row("object refused", auto sub () { return Rest::bad(); });
    return 0;
}
