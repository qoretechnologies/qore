# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

%modern

# the callers of static-method-class.q, compiled on their own: each call that the test is about has a caller of its own,
# as a large caller makes no direct call
public class X {
    private { string xown = "xown"; }
    private:internal { string xinternal = "xinternal"; }
    private string xmethod() { return "priv"; }
    private static *string over(int i) { return "X private int"; }
    public static *string over(string s) { return "X public string"; }
    string show() { return xown; }
    static *bool st_s_priv_s(string a) { *bool v = F::s_priv(a); return v; }
    *bool in_s_priv_s(string a) { *bool v = F::s_priv(a); return v; }
    static auto cl_s_priv_s(string a) { code c = *bool sub () { *bool v = F::s_priv(a); return v; }; return c(); }
    *bool re_s_priv_s(string a) { return F::s_priv(a); }
    static *bool st_s_internal_s(string a) { *bool v = F::s_internal(a); return v; }
    *bool in_s_internal_s(string a) { *bool v = F::s_internal(a); return v; }
    static auto cl_s_internal_s(string a) { code c = *bool sub () { *bool v = F::s_internal(a); return v; }; return c(); }
    *bool re_s_internal_s(string a) { return F::s_internal(a); }
    static *bool st_s_nested_s(string a) { *bool v = F::s_nested(a); return v; }
    *bool in_s_nested_s(string a) { *bool v = F::s_nested(a); return v; }
    static auto cl_s_nested_s(string a) { code c = *bool sub () { *bool v = F::s_nested(a); return v; }; return c(); }
    *bool re_s_nested_s(string a) { return F::s_nested(a); }
    static *int st_s_newown_s(string a) { *int v = F::s_newown(a); return v; }
    *int in_s_newown_s(string a) { *int v = F::s_newown(a); return v; }
    static auto cl_s_newown_s(string a) { code c = *int sub () { *int v = F::s_newown(a); return v; }; return c(); }
    *int re_s_newown_s(string a) { return F::s_newown(a); }
    static *int st_s_newown_i(int a) { *int v = F::s_newown(a); return v; }
    *int in_s_newown_i(int a) { *int v = F::s_newown(a); return v; }
    static auto cl_s_newown_i(int a) { code c = *int sub () { *int v = F::s_newown(a); return v; }; return c(); }
    *int re_s_newown_i(int a) { return F::s_newown(a); }
    static *string st_s_member_F(F a) { *string v = F::s_member(a); return v; }
    *string in_s_member_F(F a) { *string v = F::s_member(a); return v; }
    static auto cl_s_member_F(F a) { code c = *string sub () { *string v = F::s_member(a); return v; }; return c(); }
    *string re_s_member_F(F a) { return F::s_member(a); }
    static *string st_s_imember_F(F a) { *string v = F::s_imember(a); return v; }
    *string in_s_imember_F(F a) { *string v = F::s_imember(a); return v; }
    static auto cl_s_imember_F(F a) { code c = *string sub () { *string v = F::s_imember(a); return v; }; return c(); }
    *string re_s_imember_F(F a) { return F::s_imember(a); }
    static *string st_s_method_F(F a) { *string v = F::s_method(a); return v; }
    *string in_s_method_F(F a) { *string v = F::s_method(a); return v; }
    static auto cl_s_method_F(F a) { code c = *string sub () { *string v = F::s_method(a); return v; }; return c(); }
    *string re_s_method_F(F a) { return F::s_method(a); }
    static *string st_s_overload_i(int a) { *string v = F::s_overload(a); return v; }
    *string in_s_overload_i(int a) { *string v = F::s_overload(a); return v; }
    static auto cl_s_overload_i(int a) { code c = *string sub () { *string v = F::s_overload(a); return v; }; return c(); }
    *string re_s_overload_i(int a) { return F::s_overload(a); }
    static *string st_s_overload_s(string a) { *string v = F::s_overload(a); return v; }
    *string in_s_overload_s(string a) { *string v = F::s_overload(a); return v; }
    static auto cl_s_overload_s(string a) { code c = *string sub () { *string v = F::s_overload(a); return v; }; return c(); }
    *string re_s_overload_s(string a) { return F::s_overload(a); }
    static *bool st_s_loop_l(list<auto> a) { *bool v = F::s_loop(a); return v; }
    *bool in_s_loop_l(list<auto> a) { *bool v = F::s_loop(a); return v; }
    static auto cl_s_loop_l(list<auto> a) { code c = *bool sub () { *bool v = F::s_loop(a); return v; }; return c(); }
    *bool re_s_loop_l(list<auto> a) { return F::s_loop(a); }
    static *bool st_s_closure_s(string a) { *bool v = F::s_closure(a); return v; }
    *bool in_s_closure_s(string a) { *bool v = F::s_closure(a); return v; }
    static auto cl_s_closure_s(string a) { code c = *bool sub () { *bool v = F::s_closure(a); return v; }; return c(); }
    *bool re_s_closure_s(string a) { return F::s_closure(a); }
    static *bool st_s_handler_s(string a) { *bool v = F::s_handler(a); return v; }
    *bool in_s_handler_s(string a) { *bool v = F::s_handler(a); return v; }
    static auto cl_s_handler_s(string a) { code c = *bool sub () { *bool v = F::s_handler(a); return v; }; return c(); }
    *bool re_s_handler_s(string a) { return F::s_handler(a); }
    static *string st_x_member_X(X a) { *string v = F::x_member(a); return v; }
    *string in_x_member_X(X a) { *string v = F::x_member(a); return v; }
    static auto cl_x_member_X(X a) { code c = *string sub () { *string v = F::x_member(a); return v; }; return c(); }
    *string re_x_member_X(X a) { return F::x_member(a); }
    static *string st_x_imember_X(X a) { *string v = F::x_imember(a); return v; }
    *string in_x_imember_X(X a) { *string v = F::x_imember(a); return v; }
    static auto cl_x_imember_X(X a) { code c = *string sub () { *string v = F::x_imember(a); return v; }; return c(); }
    *string re_x_imember_X(X a) { return F::x_imember(a); }
    static *string st_x_method_X(X a) { *string v = F::x_method(a); return v; }
    *string in_x_method_X(X a) { *string v = F::x_method(a); return v; }
    static auto cl_x_method_X(X a) { code c = *string sub () { *string v = F::x_method(a); return v; }; return c(); }
    *string re_x_method_X(X a) { return F::x_method(a); }
    static *string st_x_overload_i(int a) { *string v = F::x_overload(a); return v; }
    *string in_x_overload_i(int a) { *string v = F::x_overload(a); return v; }
    static auto cl_x_overload_i(int a) { code c = *string sub () { *string v = F::x_overload(a); return v; }; return c(); }
    *string re_x_overload_i(int a) { return F::x_overload(a); }
    static *string st_x_overload_s(string a) { *string v = F::x_overload(a); return v; }
    *string in_x_overload_s(string a) { *string v = F::x_overload(a); return v; }
    static auto cl_x_overload_s(string a) { code c = *string sub () { *string v = F::x_overload(a); return v; }; return c(); }
    *string re_x_overload_s(string a) { return F::x_overload(a); }
    static *bool st_s_tl(*string u) { tlh = {"user": u, "k": True, "n": 5}; *bool v = F::s_tl(u); return v; }
    *bool in_s_tl(*string u) { tlh = {"user": u, "k": True, "n": 5}; *bool v = F::s_tl(u); return v; }
    static *bool st_s_tl2(*string u) { tlh = {"user": u, "k": True, "n": 5}; *bool v = F::s_tl2(u); return v; }
    *bool in_s_tl2(*string u) { tlh = {"user": u, "k": True, "n": 5}; *bool v = F::s_tl2(u); return v; }
    static *string st_s_tlover(*string u) { tlh = {"user": u, "k": True, "n": 5}; *string v = F::s_tlover(u); return v; }
    *string in_s_tlover(*string u) { tlh = {"user": u, "k": True, "n": 5}; *string v = F::s_tlover(u); return v; }
    static *string st_x_tlover(*string u) { tlh = {"user": u, "k": True, "n": 5}; *string v = F::x_tlover(u); return v; }
    *string in_x_tlover(*string u) { tlh = {"user": u, "k": True, "n": 5}; *string v = F::x_tlover(u); return v; }
    static *string gt_g_own(G g, G a) { tlh = {"user": "u"}; *string v = g.g_own(a); return v; }
    *string go_g_own(G a) { tlh = {"user": "u"}; G g(1, 0); *string v = g.g_own(a); return v; }
    static *string gt_g_hid(G g, string a) { tlh = {"user": "u"}; *string v = g.g_hid(a); return v; }
    *string go_g_hid(string a) { tlh = {"user": "u"}; G g(1, 0); *string v = g.g_hid(a); return v; }
    static *string gt_g_xmember(G g, X a) { tlh = {"user": "u"}; *string v = g.g_xmember(a); return v; }
    *string go_g_xmember(X a) { tlh = {"user": "u"}; G g(1, 0); *string v = g.g_xmember(a); return v; }
    static *string gt_g_xmethod(G g, X a) { tlh = {"user": "u"}; *string v = g.g_xmethod(a); return v; }
    *string go_g_xmethod(X a) { tlh = {"user": "u"}; G g(1, 0); *string v = g.g_xmethod(a); return v; }
    static *string gt_g_self(G g, G a) { tlh = {"user": "u"}; *string v = g.g_self(a); return v; }
    *string go_g_self(G a) { tlh = {"user": "u"}; G g(1, 0); *string v = g.g_self(a); return v; }
    static *string ct_1(X a) { tlh = {"user": "u"}; G g(a, 1); return g.got; }
    static *string ct_2(G a) { tlh = {"user": "u"}; G g(a, 2); return g.got; }
    static *string ct_3(int a) { tlh = {"user": "u"}; G g(a, 3); return g.got; }
    static *string s_f_member(X o) { *string v = f_member(o); return v; }
    *string i_f_member(X o) { *string v = f_member(o); return v; }
    static *string s_f_imember(X o) { *string v = f_imember(o); return v; }
    *string i_f_imember(X o) { return f_imember(o); }
    static *string s_f_method(X o) { *string v = f_method(o); return v; }
    *string i_f_method(X o) { return f_method(o); }
    static *string s_f_over(int a) { *string v = f_over(a); return v; }
    *string i_f_over(int a) { return f_over(a); }
    static *string s_f_closure(X o) { *string v = f_closure(o); return v; }
    static *string s_f_int(int a, X o) { *string v = f_int(a, o); return v; }
    *string i_f_int(int a, X o) { int b = a * 2; return f_int(b, o); }
    static string wr_st(X a) { F::x_write(a); return a.show(); }
}
public class C inherits P {
    private { string cown = "cown"; }
    *bool c_priv(string a) { *bool v = m_priv(a); return v; }
    *string c_imember(C a) { *string v = m_imember(a); return v; }
    *string c_xmember(C a) { *string v = m_xmember(a); return v; }
}
*bool sub fn_s_priv_s(string a) { *bool v = F::s_priv(a); return v; }
*bool sub fn_s_internal_s(string a) { *bool v = F::s_internal(a); return v; }
*bool sub fn_s_nested_s(string a) { *bool v = F::s_nested(a); return v; }
*int sub fn_s_newown_s(string a) { *int v = F::s_newown(a); return v; }
*int sub fn_s_newown_i(int a) { *int v = F::s_newown(a); return v; }
*string sub fn_s_member_F(F a) { *string v = F::s_member(a); return v; }
*string sub fn_s_imember_F(F a) { *string v = F::s_imember(a); return v; }
*string sub fn_s_method_F(F a) { *string v = F::s_method(a); return v; }
*string sub fn_s_overload_i(int a) { *string v = F::s_overload(a); return v; }
*string sub fn_s_overload_s(string a) { *string v = F::s_overload(a); return v; }
*bool sub fn_s_loop_l(list<auto> a) { *bool v = F::s_loop(a); return v; }
*bool sub fn_s_closure_s(string a) { *bool v = F::s_closure(a); return v; }
*bool sub fn_s_handler_s(string a) { *bool v = F::s_handler(a); return v; }
*string sub fn_x_member_X(X a) { *string v = F::x_member(a); return v; }
*string sub fn_x_imember_X(X a) { *string v = F::x_imember(a); return v; }
*string sub fn_x_method_X(X a) { *string v = F::x_method(a); return v; }
*string sub fn_x_overload_i(int a) { *string v = F::x_overload(a); return v; }
*string sub fn_x_overload_s(string a) { *string v = F::x_overload(a); return v; }
public class Tld {
    private { static int depth = 0; }
    static hash<auto> enter(*int scope) { return {"d": depth++, "s": scope}; }
    static leave(hash<auto> prior) { depth = prior.d; }
    static auto withheld(code c) { return c(); }
}
public class Rest {
    static auto build() { return H::build("A", {"k": (1, {"z": 2})}); }
    static auto token() { return H::token("tok", 3); }
    static auto auth(int scope) { return H::call("auth", (1, 2, {"user": "u", "n": 1}, scope)); }
    auto obuild() { return H::build("A", {"k": 1}); }
    auto oauth() { return H::call("auth", (1, 2, {"user": "u", "n": 1}, 7)); }
    static auto bad() { return H::build("A", {"o": new Mutex()}); }
}
public class App { public { const Frame = H::getCall(); static bool registered = H::setCall(Frame); } }
