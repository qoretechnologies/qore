%modern

# Regression test for qore#8291: a global declared and constructed inside a
# reference argument (\our Foo g()) must assign the global on read, allow writes
# and delete/remove through the reference, and work for nested derefs, containers,
# hashdecls, thread_local, throwing constructors, dynamic args, and namespaced
# globals in qcc -O0 and -O3 as in ast/ir/jit/tiered.

our int g_ctor_count = 0;

class RefReadCounted {
    public {
        int v;
    }
    constructor(int v = 1) {
        self.v = v;
        ++g_ctor_count;
    }
}

class ThrowingObj {
    constructor() {
        throw "CTOR-BOOM", "failed";
    }
}

hashdecl RefDeclHd {
    int x = 0;
}

string sub read_twice_type(reference<auto> r) {
    string a = type(r);
    string b = type(r);
    return a + "," + b;
}

sub write_ref(reference<auto> r, int nv) {
    r = new RefReadCounted(nv);
}

int sub read_then_write(reference<auto> r, int nv) {
    int first = r.v;
    r = new RefReadCounted(nv);
    return first;
}

int sub read_int_ref(reference<auto> r) {
    return r;
}

auto sub read_auto_ref(reference<auto> r) {
    return r;
}

int sub read_then_delete(reference<auto> r) {
    int v = r.v;
    delete r;
    return v;
}

int sub read_then_remove(reference<auto> r) {
    int v = r.v;
    auto old = remove r;
    return v + old.v;
}

string sub test_in_func() {
    g_ctor_count = 0;
    string rt = read_twice_type(\our RefReadCounted g_func_obj(5));
    return sprintf("%s:%d:%s:%d", rt, g_ctor_count, type(g_func_obj), g_func_obj.v);
}

string sub test_decl_only_in_func() {
    g_ctor_count = 0;
    string rt = read_twice_type(\our RefReadCounted g_only_in_ref(33));
    return sprintf("%s:%d", rt, g_ctor_count);
}

string sub test_dynamic_arg(int lv) {
    g_ctor_count = 0;
    string rt = read_twice_type(\our RefReadCounted g_dyn(lv));
    return sprintf("%s:%d:%s:%d", rt, g_ctor_count, type(g_dyn), g_dyn.v);
}

namespace NS1 {
    our RefReadCounted ns_var;
    string sub init_via_ref() {
        ns_var = new RefReadCounted(101);
        g_ctor_count = 0;
        string rt = read_twice_type(\our RefReadCounted g_from_ns1(101));
        return sprintf("%s:%d:%d", rt, g_ctor_count, read_int_ref(\ns_var.v));
    }
}

namespace NS2 {
    our RefReadCounted ns_var;
    string sub init_via_ref() {
        ns_var = new RefReadCounted(202);
        g_ctor_count = 0;
        string rt = read_twice_type(\our RefReadCounted g_from_ns2(202));
        return sprintf("%s:%d:%d", rt, g_ctor_count, read_int_ref(\ns_var.v));
    }
}

sub write_any_ref(reference<auto> r, auto val) {
    r = val;
}

our RefReadCounted ns_var;

string sub test_global_slot_order_fwd() {
    ::ns_var = new RefReadCounted(301);
    NS1::ns_var = new RefReadCounted(302);
    NS2::ns_var = new RefReadCounted(303);
    int r0 = read_int_ref(\::ns_var.v);
    int r1 = read_int_ref(\NS1::ns_var.v);
    int r2 = read_int_ref(\NS2::ns_var.v);
    return sprintf("%d:%d:%d:%d:%d:%d", ::ns_var.v, NS1::ns_var.v, NS2::ns_var.v, r0, r1, r2);
}

string sub test_global_slot_order_rev() {
    NS2::ns_var = new RefReadCounted(403);
    NS1::ns_var = new RefReadCounted(402);
    ::ns_var = new RefReadCounted(401);
    int r2 = read_int_ref(\NS2::ns_var.v);
    int r1 = read_int_ref(\NS1::ns_var.v);
    int r0 = read_int_ref(\::ns_var.v);
    return sprintf("%d:%d:%d:%d:%d:%d", NS2::ns_var.v, NS1::ns_var.v, ::ns_var.v, r2, r1, r0);
}

string sub test_local_vrn_in_func() {
    # Bare typed local declaration: constructor must NOT run; write mutates original local
    g_ctor_count = 0;
    write_ref(\RefReadCounted loc_bare(7), 91);
    string s1 = sprintf("%d:%s:%d", g_ctor_count, type(loc_bare), loc_bare.v);

    # Selected member on complex hash local declaration
    write_any_ref(\hash<string, int> loc_hm().a, 42);
    string s2 = sprintf("%s:%d", loc_hm.fullType(), loc_hm.a);

    # Selected index on complex list local declaration
    write_any_ref(\list<int> loc_lm()[0], 77);
    string s3 = sprintf("%s:%d", loc_lm.fullType(), loc_lm[0]);

    # Selected member on object local declaration: constructor does NOT run, write fails with RUNTIME-TYPE-ERROR
    g_ctor_count = 0;
    string s4;
    try {
        write_any_ref(\RefReadCounted loc_obj_m(7).v, 55);
        s4 = "no-err";
    } catch (hash<ExceptionInfo> ex) {
        s4 = sprintf("%s:%d", ex.err, g_ctor_count);
    }

    return sprintf("bare=%s|hm=%s|lm=%s|objm=%s", s1, s2, s3, s4);
}

string sub test_local_vrn_in_closure() {
    code c = string sub () {
        g_ctor_count = 0;
        write_ref(\RefReadCounted cls_bare(7), 92);
        code capture_bare = int sub () { return cls_bare.v; };
        write_any_ref(\hash<string, int> cls_hm().a, 84);
        write_any_ref(\list<int> cls_lm()[0], 85);
        return sprintf("%d:%d:%s:%d:%s:%d", g_ctor_count, capture_bare(), cls_hm.fullType(), cls_hm.a,
            cls_lm.fullType(), cls_lm[0]);
    };
    return c();
}

# 1. Issue #8291 exact repro at top level
g_ctor_count = 0;
printf("repro=%s\n", read_twice_type(\our RefReadCounted g_decl_obj()));
printf("repro-after=%d:%s:%d\n", g_ctor_count, type(g_decl_obj), g_decl_obj.v);

# 2. Write through reference (must lock global directly without running default ctor)
g_ctor_count = 0;
write_ref(\our RefReadCounted g_write_obj(), 42);
printf("write=%d:%s:%d\n", g_ctor_count, type(g_write_obj), g_write_obj.v);

# 3. Read then write through reference
g_ctor_count = 0;
int first_v = read_then_write(\our RefReadCounted g_rw_obj(10), 99);
printf("rw=%d:%d:%s:%d\n", first_v, g_ctor_count, type(g_rw_obj), g_rw_obj.v);

# 4. Nested member dereference (\our Foo g().v) and square-bracket dereference (\our list<int> g(10, 20)[0])
g_ctor_count = 0;
int mv = read_int_ref(\our RefReadCounted g_member_obj(7).v);
printf("member=%d:%d:%s:%d\n", mv, g_ctor_count, type(g_member_obj), g_member_obj.v);

int sqv = read_int_ref(\our list<int> g_sq(10, 20)[0]);
printf("sq=%d:%s:%d\n", sqv, g_sq.fullType(), g_sq.size());

# 5. Complex hash, hashdecl, complex list
auto ch_val = read_auto_ref(\our hash<string, int> g_ch({"a": 5}));
printf("ch=%s:%d:%s:%d\n", ch_val.fullType(), ch_val.a, g_ch.fullType(), g_ch.a);

auto hd_val = read_auto_ref(\our RefDeclHd g_hd({"x": 12}));
printf("hd=%s:%d:%s:%d\n", hd_val.fullType(), hd_val.x, g_hd.fullType(), g_hd.x);

auto cl_val = read_auto_ref(\our list<int> g_cl(1, 2, 3));
printf("cl=%s:%d:%s:%d\n", cl_val.fullType(), cl_val.size(), g_cl.fullType(), g_cl.size());

# 6. Inside a function, ref-only function, and dynamic constructor arg
printf("func=%s\n", test_in_func());
printf("refonly=%s:%s:%d\n", test_decl_only_in_func(), type(g_only_in_ref), g_only_in_ref.v);
printf("dyn=%s\n", test_dynamic_arg(64));

# 7. Namespaced functions declaring globals via \our and referencing colliding namespace globals
printf("ns1=%s:%s:%d\n", NS1::init_via_ref(), type(g_from_ns1), g_from_ns1.v);
printf("ns2=%s:%s:%d\n", NS2::init_via_ref(), type(g_from_ns2), g_from_ns2.v);

# 8. thread_local read and write through reference
g_ctor_count = 0;
string tl_rt = read_twice_type(\thread_local RefReadCounted tl_obj(55));
printf("tl-read=%s:%d:%s:%d\n", tl_rt, g_ctor_count, type(tl_obj), tl_obj.v);
g_ctor_count = 0;
write_ref(\thread_local RefReadCounted tl_write_obj(), 66);
printf("tl-write=%d:%s:%d\n", g_ctor_count, type(tl_write_obj), tl_write_obj.v);

# 9. delete and remove through reference
g_ctor_count = 0;
int del_v = read_then_delete(\our RefReadCounted g_del(88));
printf("del=%d:%d:%s\n", del_v, g_ctor_count, type(g_del));
g_ctor_count = 0;
int rem_v = read_then_remove(\our RefReadCounted g_rem(77));
printf("rem=%d:%d:%s\n", rem_v, g_ctor_count, type(g_rem));

# 10. Constructor throwing an exception
try {
    read_auto_ref(\our ThrowingObj g_throw());
    printf("throw=no-err\n");
} catch (hash<ExceptionInfo> ex) {
    printf("throw=%s:%s:%s\n", ex.err, ex.desc, type(g_throw));
}

# 11. Typed local declarations (bare and selected member/index) in function, closure, and top level
printf("loc-func=%s\n", test_local_vrn_in_func());
printf("loc-closure=%s\n", test_local_vrn_in_closure());
write_any_ref(\hash<string, int> top_loc_hm().k, 123);
write_any_ref(\list<int> top_loc_lm()[0], 456);
printf("loc-top=%s:%d:%s:%d\n", top_loc_hm.fullType(), top_loc_hm.k, top_loc_lm.fullType(), top_loc_lm[0]);

# 12. Colliding global names in both slot orders (ordinary refs and PARSE_REF)
printf("order-fwd=%s\n", test_global_slot_order_fwd());
printf("order-rev=%s\n", test_global_slot_order_rev());
