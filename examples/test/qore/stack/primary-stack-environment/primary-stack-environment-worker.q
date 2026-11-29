%modern
# Copyright 2026 Qore Technologies, s.r.o.
# the script of primary-stack-environment.qtest, run in each execution mode with the stack size limit and the
# environment of the case: recurses without bound in the primary thread and prints the error that stopped the
# recursion ("ERROR: <err>") and the depth that it reached ("DEPTH: <n>"), then "STATUS: done"

#! the depth of the deepest call of the recursion
/** Recorded without a call, as a call made at the stack limit fails
*/
our int depth = 0;

#! the recursion depth at which the recursion stops if its calls use no stack, so that it cannot run for ever
const MaxDepth = 10000000;

int sub recurse(int n) {
    depth = n;
    if (n == MaxDepth) {
        throw "RECURSION-DEPTH-ERROR", sprintf("the recursion reached depth %d without reaching the stack limit", n);
    }
    return recurse(n + 1) + 1;
}

printf("TID: %d\n", gettid());
try {
    recurse(1);
    printf("ERROR: none\n");
} catch (hash<ExceptionInfo> ex) {
    printf("ERROR: %s\n", ex.err);
}
printf("DEPTH: %d\n", depth);
printf("STATUS: done\n");
