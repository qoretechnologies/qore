# Check that both constants resolve and that multiplying 6 by 42 returns 252.
# Load lib.qc before main.q and call compute() in the same program.
# The AOT example uses examples/aot/qo_script_test.sh and a Qore build with qcc.

%modern

int sub compute() {
    Helper h();
    # 6 * 42 = 252 — correct only if Local::Magic's init-func ran and
    # populated the saved_val before compute() executes.
    int result = h.multiply(6, Local::Magic);
    if (result != 252) {
        throw "SCRIPT-TEST-ERROR",
            sprintf("compute() got %d; expected 252 "
                "(6 * Local::Magic=%d)", result, Local::Magic);
    }
    # Namespace-constant variant: LibConsts::Answer == 42.
    if (LibConsts::Answer != 42) {
        throw "SCRIPT-TEST-ERROR",
            sprintf("LibConsts::Answer got %d; expected 42",
                LibConsts::Answer);
    }
    return result;
}
