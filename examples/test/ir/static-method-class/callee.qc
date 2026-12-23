# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

%modern

# the callees of static-method-class.q, compiled on their own: see static-method-class.qtest
public thread_local *hash<auto> tlh;
public final class F {
    public { int id; }
    private { string own = "own"; }
    private:internal { string intern = "intern"; }
    constructor(int i) { id = i; }
    private constructor(string s) { id = 99; }
    static *bool s_priv(auto a) { return exists base(a); }
    static *bool s_internal(auto a) { return exists ibase(a); }
    static *bool s_nested(auto a) { return nest(a); }
    static *int s_newown(auto a) { F f(a); return f.id; }
    static *string s_member(auto o) { return o.own; }
    static *string s_imember(auto o) { return o.intern; }
    static *string s_method(auto o) { return o.own_method(); }
    static *string s_overload(auto a) { return over(a); }
    static *bool s_loop(auto l) { *bool rv; foreach auto a in (l) { rv = exists base(a); } return rv; }
    static *bool s_closure(auto a) { code c = *bool sub (auto x) { return exists base(x); }; return c(a); }
    static *bool s_handler(auto a) { on_exit { base(a); } try { return exists base(a); } catch (hash<ExceptionInfo> ex) { rethrow; } }
    static *bool s_tl(*string u) { return exists base(tlh.user); }
    static *bool s_tl2(*string u) { *string t = base(tlh.user ?? tlh.y); if (u.val() && base(u) !== t) { return; } return tlh.k; }
    static *string s_tlover(*string u) { return over(tlh.n); }
    static *string x_tlover(*string u) { return X::over(tlh.n); }
    # private members, methods and variants of the class of the caller
    static *string x_member(auto o) { return o.xown; }
    static *string x_imember(auto o) { return o.xinternal; }
    static *string x_method(auto o) { return o.xmethod(); }
    static *string x_overload(auto a) { return X::over(a); }
    static x_write(auto o) { o.xown = "changed"; }
    private static *string base(*string u) { return (u =~ x/^([^:]+)/)[0]; }
    private:internal static *string ibase(*string u) { return (u =~ x/^([^:]+)/)[0]; }
    private static *bool nest(*string u) { auto a = u; return exists ibase(a); }
    private static *string over(int i) { return "private int"; }
    public static *string over(string s) { return "public string"; }
    private string own_method() { return "own_method"; }
}
public class P {
    private { string pown = "pown"; }
    private:internal { string pintern = "pintern"; }
    public final *bool m_priv(auto a) { return exists pbase(a); }
    public final *string m_imember(auto o) { return o.pintern; }
    public final *string m_xmember(auto o) { return o.cown; }
    private:internal *string pbase(*string u) { return u; }
}
public final class G {
    public { *string got; }
    private { string gown = "gown"; }
    constructor(auto o, int k) { if (k == 1) { got = o.xown; } else if (k == 2) { got = o.gown; } else if (k == 3) { got = hid(tlh.user); } }
    *string g_own(auto o) { return o.gown; }
    *string g_hid(*string u) { return hid(tlh.user); }
    *string g_xmember(auto o) { return o.xown; }
    *string g_xmethod(auto o) { return o.xmethod(); }
    *string g_self(auto o) { return g_own(o); }
    private *string hid(*string s) { return s; }
}

# functions, which run in no class
public *string sub f_member(auto o) { return o.xown; }
public *string sub f_imember(auto o) { return o.xinternal; }
public *string sub f_method(auto o) { return o.xmethod(); }
public *string sub f_over(auto a) { return X::over(a); }
public auto sub f_ref(auto a) { return call_static_method("X", "over", a); }
public *string sub f_closure(auto o) { code c = *string sub () { return o.xown; }; return c(); }
public *string sub f_int(int a, auto o) { return o.xown; }

# a chain of calls through a stored call reference to a private static method, and closures
public final class H {
    private:internal { static *code host_frame; static Mutex lck(); }
    static code getCall() { return \H::runIntern(); }
    static bool setCall(code c) { AutoLock al(lck); host_frame = c; return True; }
    static auto build(string cls, *hash<auto> config) { return H::callIntern("build", (cls, config)); }
    static auto token(string token, *int scope) { return H::callIntern("getTokenInfo", (token, scope)); }
    static auto call(string op, *list<auto> args) { return H::callIntern(op, args); }
    private:internal static auto callIntern(string op, *list<auto> args) {
        *code c;
        { AutoLock al(lck); c = host_frame; }
        if (!c) { throw "NO-FRAME"; }
        return c(op, args);
    }
    private:internal static auto runIntern(string op, *list<auto> args) {
        H::checkHostValue(op, args);
        hash<auto> saved = {};
        on_exit { saved.x = 1; }
        hash<auto> prior = Tld::enter(H::scopeOf(op, args));
        on_exit Tld::leave(prior);
        return Tld::withheld(auto sub () { return H::runOp(op, args); });
    }
    private:internal static *int scopeOf(string op, *list<auto> args) {
        switch (op) { case "auth": return args[3]; case "getTokenInfo": return args[1]; }
    }
    private:internal static auto runOp(string op, *list<auto> args) {
        switch (op) {
            case "build": return H::buildIntern(args[0], args[1]);
            case "getTokenInfo": return H::tokenInScope(args[0], args[1]);
            case "auth": {
                hash<auto> cx = args[2];
                if (!H::inScope(\cx, args[3])) { H::outOfScope(op); }
                return cx;
            }
        }
        throw "UNKNOWN", op;
    }
    private:internal static outOfScope(string op) { throw "OUT-OF-SCOPE", op; }
    private:internal static checkHostValue(string op, auto v) {
        if (v.typeCode() == NT_OBJECT) { throw "OBJECT", op; }
        switch (v.typeCode()) {
            case NT_LIST: foreach auto e in (v) { H::checkHostValue(op, e); } break;
            case NT_HASH: foreach string k in (keys v) { H::checkHostValue(op, v{k}); } break;
        }
    }
    private:internal static hash<auto> buildIntern(string cls, hash<auto> config = {}) { return {"cls": cls, "config": config}; }
    private:internal static *hash<auto> tokenInScope(string token, *int scope) { return {"token": token, "scope": scope}; }
    private:internal static bool inScope(reference<hash<auto>> cx, *int scope) { cx.scope = scope; return scope === 7; }
}
