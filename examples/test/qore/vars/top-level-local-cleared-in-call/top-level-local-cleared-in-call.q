%modern
%allow-weak-references

class T {
    public {
        int id;
    }

    constructor(int i) {
        id = i;
    }

    destructor() {
        printf("dtor %d\n", id);
    }

    dropSelf() {
        printf("in dropSelf %d before\n", id);
        remove o;
        printf("in dropSelf %d after\n", id);
    }
}

class QuietT {
    public {
        int id;
    }

    constructor(int i) {
        id = i;
    }

    destructor() {
        push hot_events, sprintf("dtor:%d", id);
    }
}

class Killer {
    destructor() {
        remove o;
        printf("killer cleared o\n");
    }
}

auto o;
auto cl_o;
*T to;
T to2(500);
any ao;
list<auto> tl;
hash<auto> th;
*code tc;
auto fo;
int rx = 10;
int si = 0;
*QuietT hot_o;
list<string> hot_events = ();
union<int, T> uo = 0;
auto fe_o;
string ref_str_target;
list<auto> ref_list_uninit;
list<auto> ref_list_weak = (1, 2);
hash<auto> ref_hash_weak = {"a": 1};
string ref_try_str;

sub drop_o() {
    remove o;
    printf("dropped\n");
}

sub replace_o(int next_id) {
    o = new T(next_id);
    printf("replaced %d\n", next_id);
}

sub clear_o() {
    o = NOTHING;
    printf("cleared\n");
}

sub drop_typed() {
    remove to;
    printf("dropped typed\n");
}

sub replace_typed(int next_id) {
    to2 = new T(next_id);
    printf("replaced typed %d\n", next_id);
}

sub drop_any() {
    remove ao;
    printf("dropped any\n");
}

sub drop_code() {
    remove tc;
    printf("dropped code\n");
}

sub drop_fo() {
    remove fo;
    printf("dropped fo\n");
}

sub drop_uo() {
    uo = 0;
    printf("dropped uo\n");
}

sub drop_fe_o() {
    remove fe_o;
    printf("dropped fe_o\n");
}

auto sub identity(auto x) {
    return x;
}

sub push_tl() {
    push tl, 3;
}

sub set_th() {
    th.b = 2;
}

sub bump_si() {
    si += 100;
}

sub f_arg(auto a, auto b) {
    printf("f_arg got %d\n", a.id);
}

sub run_load_and_drop() {
    int x = o.id;
    drop_o();
    printf("run_load_and_drop (%d)\n", x);
}

sub run_with_on_exit() {
    on_exit {
        drop_o();
        printf("on_exit after drop\n");
    }
    int x = o.id;
    printf("before on_exit (%d)\n", x);
}

sub hot_drop() {
    remove hot_o;
    push hot_events, "dropped";
}

sub hot_step(int i) {
    hot_o = new QuietT(i);
    int x = hot_o.id;
    hot_drop();
    push hot_events, sprintf("after:%d", x);
}

# 1. Exact qore#9644 reproducer: top-level store followed by callee remove
printf("=== 1. top-level store + callee remove ===\n");
o = new T(0);
drop_o();
printf("after drop\n");

# 2. Top-level read before callee remove (exercises LoadLocal + IR slot cache)
printf("=== 2. top-level read + callee remove ===\n");
o = new T(1);
int id1 = o.id;
drop_o();
printf("after read drop (%d)\n", id1);

# 3. Callee reads top-level local then calls drop_o()
printf("=== 3. function read + callee remove ===\n");
o = new T(2);
run_load_and_drop();
printf("after run_load_and_drop\n");

# 4. Callee replaces and clears with NOTHING
printf("=== 4. callee replace + clear ===\n");
o = new T(3);
replace_o(4);
printf("after replace\n");
clear_o();
printf("after clear\n");

# 5. Typed top-level locals (*T, T, any, *code)
printf("=== 5. typed top-level locals ===\n");
to = new T(5);
int id5 = to.id;
drop_typed();
printf("after drop_typed (%d)\n", id5);

int id500 = to2.id;
replace_typed(6);
printf("after replace_typed (%d -> %d)\n", id500, to2.id);

ao = new T(7);
int id7 = ao.id;
drop_any();
printf("after drop_any (%d)\n", id7);

{
    T cap(8);
    tc = sub () { int _ = cap.id; };
}
drop_code();
printf("after drop_code\n");

# 6. Top-level container mutated in place by callee (weak ref must observe in-place change, no spurious CoW)
printf("=== 6. top-level container in-place mutation ===\n");
tl = (1, 2);
auto wl := tl;
int tl_len = tl.size();
push_tl();
printf("tl=%y wl=%y prev_len=%d\n", tl, wl, tl_len);

th = {"a": 1};
auto wh := th;
int th_a = th.a;
set_th();
printf("th=%y wh=%y prev_a=%d\n", th, wh, th_a);

# 7. Destructor-triggered clear without explicit drop call
printf("=== 7. destructor-triggered clear ===\n");
o = new T(9);
{
    Killer k();
}
printf("after killer\n");

# 8. Closure and on_exit handler clearing top-level local
printf("=== 8. closure and on_exit ===\n");
code drop_cl = sub () {
    remove cl_o;
    printf("closure dropped\n");
};
cl_o = new T(10);
drop_cl();
printf("after closure\n");

o = new T(11);
run_with_on_exit();
printf("after on_exit\n");

# 9. Argument and receiver lifetime safety (must NOT UAF when drop runs before consumer finishes)
printf("=== 9. argument and receiver safety ===\n");
o = new T(12);
f_arg(o, drop_o());
printf("after f_arg(o, drop)\n");

f_arg(o = new T(13), drop_o());
printf("after f_arg(o = new, drop)\n");

o = new T(14);
o.dropSelf();
printf("after dropSelf\n");

# 10. Reference in untyped/any top-level local + fused int ops + cached scalar top-level local
printf("=== 10. references, fused int ops, scalar cache ===\n");
auto r = \rx;
r = 42;
printf("rx=%d r=%d\n", rx, r);

any ra = \rx;
ra = 99;
printf("rx=%d ra=%d\n", rx, ra);

auto fi = 1;
++fi;
fi += 4;
printf("fi=%d\n", fi);

int fsum = 0;
fo = new T(15);
fsum += fo;
drop_fo();
printf("after fo fsum=%d\n", fsum);

for (int i = 0; i < 10; ++i) {
    si += i;
}
bump_si();
printf("si=%d\n", si);

# 11. Hot function in tiered mode (exceeds default JIT threshold of 100)
printf("=== 11. hot tiered function ===\n");
int hot_ok = 0;
for (int i = 0; i < 150; ++i) {
    hot_events = ();
    hot_step(i);
    if (hot_events == (sprintf("dtor:%d", i), "dropped", sprintf("after:%d", i))) {
        ++hot_ok;
    } else {
        printf("MISMATCH at %d: %y\n", i, hot_events);
        break;
    }
}
printf("hot_ok=%d\n", hot_ok);

# 12. Top-level auto reference compound assignment (+=), union, foreach, weak receiver, self/chained assign
printf("=== 12. auto ref +=, union, foreach, weak receiver, self/chained assign ===\n");
auto rs = \ref_str_target;
rs += 42;
printf("ref_str=%y (%s)\n", ref_str_target, ref_str_target.type());

auto rlu = \ref_list_uninit;
rlu += 42;
printf("ref_list_uninit=%y (%s)\n", ref_list_uninit, ref_list_uninit.type());

auto w_rl := ref_list_weak;
auto rlw = \ref_list_weak;
rlw += 3;
printf("ref_list_weak=%y weak=%y\n", ref_list_weak, w_rl);

auto w_rh := ref_hash_weak;
auto rhw = \ref_hash_weak;
rhw += {"b": 2};
printf("ref_hash_weak=%y weak=%y\n", ref_hash_weak, w_rh);

auto rtry = \ref_try_str;
try {
    rtry += 77;
} catch (hash<ExceptionInfo> ex) {
    printf("UNEXPECTED: %s: %s\n", ex.err, ex.desc);
}
printf("ref_try_str=%y (%s)\n", ref_try_str, ref_try_str.type());

uo = new T(16);
drop_uo();
printf("after drop_uo\n");

foreach fe_o in ((new T(17),)) {
    int fid = fe_o.id;
    drop_fe_o();
    printf("after drop_fe_o (%d)\n", fid);
}

o = new T(18);
auto w_recv := o;
w_recv.dropSelf();
printf("after weak dropSelf\n");

o = new T(19);
o = identity(o);
drop_o();
printf("after self-assign drop\n");

auto chain_a = o = new T(20);
drop_o();
printf("chain_a=%d\n", chain_a.id);
remove chain_a;
printf("after chain_a\n");

# Clean up to2 explicitly at end for deterministic output
printf("=== done ===\n");
