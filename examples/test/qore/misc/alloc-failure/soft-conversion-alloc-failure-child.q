# Copyright (C) 2026 Qore Technologies, s.r.o.
# A value converted to a soft type raises MEMORY-ALLOCATION-ERROR if the memory for the new value cannot be allocated,
# and the value converted keeps its content and its one owner (qore#10028).  Each case is run with each of the
# allocations of the conversion failing in turn (arm(); debug builds) until it needs no more; at least one must fail.
# The cases are written out for each type, as a call with a known target is what compiled code does without the generic
# call code.  See soft-conversion-alloc-failure.qtest
%modern

# new values for each call, so that a reference too many is noticed
string sub text() {
    return strmul("0123456789", 10);
}

number sub num() {
    return 12345678901234567890.123456789n;
}

int sub big() {
    return 1234567890123456789;
}

hash<auto> sub mk() {
    int one = 1;
    return {"a": one, "b": 2};
}

# makes the n-th allocation of a string's or a list's storage and, for the first one, the buffer of a binary value fail
sub arm(int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
}

sub disarm() {
    dbg_fail_allocation(0);
    dbg_fail_binary_reserve_over(0);
}

# ---- softbinary from string
class C_sb {
    public {
        softbinary m;
    }

    softbinary method(string v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static softbinary smethod(string v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

softbinary sub ret_sb(string v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_sb(softbinary v) {
}

hash<auto> sub sb_0(int n) {
    string v = text();
    *string err;
    {
        try {
            auto r = ret_sb(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_1(int n) {
    string v = text();
    *string err;
    {
        C_sb c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_2(int n) {
    string v = text();
    *string err;
    {
        try {
            auto r = C_sb::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_3(int n) {
    string v = text();
    *string err;
    {
        code f = softbinary sub (string x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_4(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            take_sb(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_5(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            softbinary r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_6(int n) {
    string v = text();
    *string err;
    {
        C_sb c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub sb_7(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<softbinary>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

# ---- *softbinary from string
class C_osb {
    public {
        *softbinary m;
    }

    *softbinary method(string v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static *softbinary smethod(string v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

*softbinary sub ret_osb(string v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_osb(*softbinary v) {
}

hash<auto> sub osb_0(int n) {
    string v = text();
    *string err;
    {
        try {
            auto r = ret_osb(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_1(int n) {
    string v = text();
    *string err;
    {
        C_osb c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_2(int n) {
    string v = text();
    *string err;
    {
        try {
            auto r = C_osb::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_3(int n) {
    string v = text();
    *string err;
    {
        code f = *softbinary sub (string x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_4(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            take_osb(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_5(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            *softbinary r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_6(int n) {
    string v = text();
    *string err;
    {
        C_osb c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

hash<auto> sub osb_7(int n) {
    string v = text();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<*softbinary>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == text()};
}

# ---- softstring from number
class C_ss {
    public {
        softstring m;
    }

    softstring method(number v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static softstring smethod(number v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

softstring sub ret_ss(number v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_ss(softstring v) {
}

hash<auto> sub ss_0(int n) {
    number v = num();
    *string err;
    {
        try {
            auto r = ret_ss(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_1(int n) {
    number v = num();
    *string err;
    {
        C_ss c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_2(int n) {
    number v = num();
    *string err;
    {
        try {
            auto r = C_ss::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_3(int n) {
    number v = num();
    *string err;
    {
        code f = softstring sub (number x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_4(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            take_ss(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_5(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            softstring r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_6(int n) {
    number v = num();
    *string err;
    {
        C_ss c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub ss_7(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<softstring>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

# ---- *softstring from number
class C_oss {
    public {
        *softstring m;
    }

    *softstring method(number v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static *softstring smethod(number v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

*softstring sub ret_oss(number v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_oss(*softstring v) {
}

hash<auto> sub oss_0(int n) {
    number v = num();
    *string err;
    {
        try {
            auto r = ret_oss(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_1(int n) {
    number v = num();
    *string err;
    {
        C_oss c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_2(int n) {
    number v = num();
    *string err;
    {
        try {
            auto r = C_oss::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_3(int n) {
    number v = num();
    *string err;
    {
        code f = *softstring sub (number x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_4(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            take_oss(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_5(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            *softstring r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_6(int n) {
    number v = num();
    *string err;
    {
        C_oss c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

hash<auto> sub oss_7(int n) {
    number v = num();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<*softstring>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == num()};
}

# ---- softstring from int
class C_ssi {
    public {
        softstring m;
    }

    softstring method(int v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static softstring smethod(int v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

softstring sub ret_ssi(int v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_ssi(softstring v) {
}

hash<auto> sub ssi_0(int n) {
    int v = big();
    *string err;
    {
        try {
            auto r = ret_ssi(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_1(int n) {
    int v = big();
    *string err;
    {
        C_ssi c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_2(int n) {
    int v = big();
    *string err;
    {
        try {
            auto r = C_ssi::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_3(int n) {
    int v = big();
    *string err;
    {
        code f = softstring sub (int x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_4(int n) {
    int v = big();
    *string err;
    {
        try {
            arm(n);
            take_ssi(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_5(int n) {
    int v = big();
    *string err;
    {
        try {
            arm(n);
            softstring r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_6(int n) {
    int v = big();
    *string err;
    {
        C_ssi c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

hash<auto> sub ssi_7(int n) {
    int v = big();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<softstring>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == big()};
}

# ---- softlist<auto> from hash<auto>
class C_sl {
    public {
        softlist<auto> m;
    }

    softlist<auto> method(hash<auto> v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static softlist<auto> smethod(hash<auto> v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

softlist<auto> sub ret_sl(hash<auto> v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_sl(softlist<auto> v) {
}

hash<auto> sub sl_0(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            auto r = ret_sl(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_1(int n) {
    hash<auto> v = mk();
    *string err;
    {
        C_sl c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_2(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            auto r = C_sl::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_3(int n) {
    hash<auto> v = mk();
    *string err;
    {
        code f = softlist<auto> sub (hash<auto> x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_4(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            take_sl(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_5(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            softlist<auto> r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_6(int n) {
    hash<auto> v = mk();
    *string err;
    {
        C_sl c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub sl_7(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<softlist<auto>>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

# ---- *softlist<auto> from hash<auto>
class C_osl {
    public {
        *softlist<auto> m;
    }

    *softlist<auto> method(hash<auto> v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }

    static *softlist<auto> smethod(hash<auto> v, int n) {
        dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
        dbg_fail_allocation(n, 0);
        return v;
    }
}

*softlist<auto> sub ret_osl(hash<auto> v, int n) {
    dbg_fail_binary_reserve_over(n == 1 ? 8 : 0);
    dbg_fail_allocation(n, 0);
    return v;
}

sub take_osl(*softlist<auto> v) {
}

hash<auto> sub osl_0(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            auto r = ret_osl(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_1(int n) {
    hash<auto> v = mk();
    *string err;
    {
        C_osl c();
        try {
            auto r = c.method(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_2(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            auto r = C_osl::smethod(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_3(int n) {
    hash<auto> v = mk();
    *string err;
    {
        code f = *softlist<auto> sub (hash<auto> x, int i) {
            dbg_fail_binary_reserve_over(i == 1 ? 8 : 0);
            dbg_fail_allocation(i, 0);
            return x;
        };
        try {
            auto r = f(v, n);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_4(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            take_osl(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_5(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            *softlist<auto> r = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_6(int n) {
    hash<auto> v = mk();
    *string err;
    {
        C_osl c();
        try {
            arm(n);
            c.m = v;
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

hash<auto> sub osl_7(int n) {
    hash<auto> v = mk();
    *string err;
    {
        try {
            arm(n);
            auto r = cast<*softlist<auto>>(v);
            disarm();
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            err = ex.err;
        }
    }
    return {"err": err, "same": v == mk()};
}

# ---- the value of a reference is converted to the type of the parameter; once the call has returned, the variable has
# the new value, also if an allocation of the code after it (the arguments of disarm()) fails
sub take_rsb(reference<softbinary> v) {
}

hash<auto> sub rsb(int n) {
    auto v = text();
    bool done;
    *string err;
    try {
        arm(n);
        take_rsb(\v);
        done = True;
        disarm();
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        err = ex.err;
    }
    return {"err": err, "same": done || v === text()};
}

sub take_rss(reference<softstring> v) {
}

hash<auto> sub rss(int n) {
    auto v = num();
    bool done;
    *string err;
    try {
        arm(n);
        take_rss(\v);
        done = True;
        disarm();
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        err = ex.err;
    }
    return {"err": err, "same": done || v === num()};
}

sub take_rsi(reference<softint> v) {
}

hash<auto> sub rsi(int n) {
    auto v = num().toString();
    bool done;
    *string err;
    try {
        arm(n);
        take_rsi(\v);
        done = True;
        disarm();
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        err = ex.err;
    }
    return {"err": err, "same": done || v === num().toString()};
}

# ---- an argument that is not given is converted to an empty list
sub take_missing(softlist<auto> v) {
}

hash<auto> sub msl(int n) {
    # made here: compiled code makes a literal where it is used
    string name = "take_missing";
    *string err;
    try {
        arm(n);
        call_function(name);
        disarm();
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        err = ex.err;
    }
    return {"err": err, "same": True};
}

# runs a case with each of its allocations failing in turn until it succeeds; with arguments, only the cases named;
# no_memory: the conversion itself needs no memory, so that there can be no allocation to fail
sub sweep(string label, code c, *bool no_memory) {
    if (ARGV && !inlist(label, ARGV)) {
        return;
    }
    for (int n = 1; n < 100; ++n) {
        int before = dbg_live_hash_count();
        *string err;
        bool same;
        {
            hash<auto> r = c(n);
            err = r.err;
            same = r.same;
        }
        # counted when the case's values, and its result, are released
        int leaked = dbg_live_hash_count() - before;
        if (!err) {
            printf("%s: %s\n", label, n == 1 && !no_memory ? "NO allocation failed" : "every allocation fails cleanly");
            return;
        }
        if (err != "MEMORY-ALLOCATION-ERROR" || !same || leaked) {
            printf("%s: allocation %d: %s, input %s, leaked hashes: %d\n", label, n, err,
                same ? "unchanged" : "CHANGED", leaked);
            return;
        }
    }
    printf("%s: the conversion never succeeded\n", label);
}

sweep("softbinary from string, return value of a function", \sb_0());
sweep("softbinary from string, return value of a method", \sb_1());
sweep("softbinary from string, return value of a static method", \sb_2());
sweep("softbinary from string, return value of a closure", \sb_3());
sweep("softbinary from string, argument", \sb_4());
sweep("softbinary from string, local variable", \sb_5());
sweep("softbinary from string, member", \sb_6());
sweep("softbinary from string, cast", \sb_7());
sweep("*softbinary from string, return value of a function", \osb_0());
sweep("*softbinary from string, return value of a method", \osb_1());
sweep("*softbinary from string, return value of a static method", \osb_2());
sweep("*softbinary from string, return value of a closure", \osb_3());
sweep("*softbinary from string, argument", \osb_4());
sweep("*softbinary from string, local variable", \osb_5());
sweep("*softbinary from string, member", \osb_6());
sweep("*softbinary from string, cast", \osb_7());
sweep("softstring from number, return value of a function", \ss_0());
sweep("softstring from number, return value of a method", \ss_1());
sweep("softstring from number, return value of a static method", \ss_2());
sweep("softstring from number, return value of a closure", \ss_3());
sweep("softstring from number, argument", \ss_4());
sweep("softstring from number, local variable", \ss_5());
sweep("softstring from number, member", \ss_6());
sweep("softstring from number, cast", \ss_7());
sweep("*softstring from number, return value of a function", \oss_0());
sweep("*softstring from number, return value of a method", \oss_1());
sweep("*softstring from number, return value of a static method", \oss_2());
sweep("*softstring from number, return value of a closure", \oss_3());
sweep("*softstring from number, argument", \oss_4());
sweep("*softstring from number, local variable", \oss_5());
sweep("*softstring from number, member", \oss_6());
sweep("*softstring from number, cast", \oss_7());
sweep("softstring from int, return value of a function", \ssi_0());
sweep("softstring from int, return value of a method", \ssi_1());
sweep("softstring from int, return value of a static method", \ssi_2());
sweep("softstring from int, return value of a closure", \ssi_3());
sweep("softstring from int, argument", \ssi_4());
sweep("softstring from int, local variable", \ssi_5());
sweep("softstring from int, member", \ssi_6());
sweep("softstring from int, cast", \ssi_7());
sweep("softlist<auto> from hash<auto>, return value of a function", \sl_0());
sweep("softlist<auto> from hash<auto>, return value of a method", \sl_1());
sweep("softlist<auto> from hash<auto>, return value of a static method", \sl_2());
sweep("softlist<auto> from hash<auto>, return value of a closure", \sl_3());
sweep("softlist<auto> from hash<auto>, argument", \sl_4());
sweep("softlist<auto> from hash<auto>, local variable", \sl_5());
sweep("softlist<auto> from hash<auto>, member", \sl_6());
sweep("softlist<auto> from hash<auto>, cast", \sl_7());
sweep("*softlist<auto> from hash<auto>, return value of a function", \osl_0());
sweep("*softlist<auto> from hash<auto>, return value of a method", \osl_1());
sweep("*softlist<auto> from hash<auto>, return value of a static method", \osl_2());
sweep("*softlist<auto> from hash<auto>, return value of a closure", \osl_3());
sweep("*softlist<auto> from hash<auto>, argument", \osl_4());
sweep("*softlist<auto> from hash<auto>, local variable", \osl_5());
sweep("*softlist<auto> from hash<auto>, member", \osl_6());
sweep("*softlist<auto> from hash<auto>, cast", \osl_7());
sweep("softbinary from string, reference parameter", \rsb());
sweep("softstring from number, reference parameter", \rss());
sweep("softint from string, reference parameter", \rsi(), True);
sweep("softlist<auto>, argument not given", \msl());
