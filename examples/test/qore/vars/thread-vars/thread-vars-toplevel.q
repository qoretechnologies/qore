# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the top-level code of thread-vars.qtest (qore#2685): it runs in every execution mode and as AOT executables, and its
# output is compared with that of the AST interpreter

%modern
%allow-debugger

namespace N {
    thread_local *int nt;
}

# used only by the top-level code: a value set while the top-level code waits in a call is the value it reads next
int z = 1;
# also used by a function
int w = 1;
# used by a closure
int c = 1;
# declared with a type that requires a value, and assigned later
string late;
thread_local int t = 1;
our int g = 1;

sub use_w() {
    w += 0;
}

code use_c = sub () { c += 0; };

sub setter() {
    set_thread_var_value("z", 5);
    set_thread_var_value("w", 6);
    set_thread_var_value("c", 7);
    set_thread_var_value("t", 8);
    set_thread_var_value("N::nt", 9);
}

# returns the variables of get_thread_vars() as "name=type:value" strings, sorted
list<string> sub vars() {
    # a code value is given by its type, as its text has its address
    list<string> l = map sprintf("%s=%s:%s%s%s", $1.key, $1.value.type,
        $1.value.value.typeCode() == NT_CLOSURE ? "<closure>" : sprintf("%y", $1.value.value),
        $1.value.declaredType ? " (" + $1.value.declaredType + ")" : "",
        $1.value.unassigned ? " unassigned" : ""), get_thread_vars().pairIterator();
    return sort(l);
}

int a = z + 1;
setter();
printf("after call: z=%d w=%d c=%d t=%d nt=%d a=%d\n", z, w, c, t, N::nt, a);

int s = 0;
for (int i = 0; i < 3; ++i) {
    s += z;
    setter();
    z = 9;
}
printf("loop: s=%d z=%d\n", s, z);

foreach string v in (vars()) {
    printf("var %s\n", v);
}

# the values are converted to the declared types as an assignment converts them, or refused
foreach list<auto> args in (
        ("z", "text"), ("z", 2.0), ("nosuch", 1), ("g", 2), ("N::nosuch", 1), ("t", "x")) {
    try {
        set_thread_var_value(args[0], args[1]);
        printf("set %s=%y: ok\n", args[0], args[1]);
    } catch (hash<ExceptionInfo> ex) {
        printf("set %s=%y: %s\n", args[0], args[1], ex.err);
    }
}
printf("z=%y g=%d\n", z, g);

# another thread has its own values, and its sets do not change those of this thread
%disable-warning unassigned-variable
our Queue q();
sub in_thread() {
    q.push(vars());
    set_thread_var_value("z", 100);
    set_thread_var_value("t", 101);
    q.push(sprintf("thread: z=%y t=%y", z, t));
}
background in_thread();
%enable-warning unassigned-variable
foreach string v in (q.get()) {
    printf("thread var %s\n", v);
}
printf("%s\n", q.get());
printf("main: z=%d t=%d\n", z, t);

late = "assigned";
use_w();
use_c();
