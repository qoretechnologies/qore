# loader of the AOT modules of call-local-alloc-failure.qtest (qore#8470): loads the module given (the path of the
# .qmod and the module's name) with the n-th instantiation of a local variable from now on armed to fail
# (dbg_fail_local_var_instantiation(); 0: none), and prints the outcome on one line: the instantiations that failed,
# the variables left above a frame boundary, the growth of the thread's local and closure variable stacks, the value
# that the module's init closure set and the exception
#
# With "del" as the fourth argument, the module is loaded without a failure, and the n-th instantiation is armed to
# fail when the script ends, so that it fails in the module's del closure, which runs when the module is unloaded at
# the end of the process; the exception is reported as an unhandled exception
#
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

int n = ARGV[0].toInt();
string path = ARGV[1];
string name = ARGV[2];
bool del = ARGV[3] == "del";

dbg_local_var_instantiation_failures();
dbg_frame_boundary_leftovers();
int local_before = qore_test_local_var_stack_size();
int closure_before = qore_test_closure_var_stack_size();
*string err;
try {
    dbg_fail_local_var_instantiation(del ? 0 : n);
    load_module(path);
} catch (hash<ExceptionInfo> ex) {
    err = ex.err;
}
dbg_fail_local_var_instantiation(0);
hash<auto> failures = dbg_local_var_instantiation_failures();
hash<auto> leftovers = dbg_frame_boundary_leftovers();
int value = err ? -1 : call_function(name + "::get_value");
printf("failures=%d leftovers=%d,%d growth=%d,%d value=%d err=%s\n", failures.local + failures.closure,
    leftovers.local, leftovers.closure, qore_test_local_var_stack_size() - local_before,
    qore_test_closure_var_stack_size() - closure_before, value, err ?? "-");
flush();
if (del) {
    dbg_fail_local_var_instantiation(n);
}
