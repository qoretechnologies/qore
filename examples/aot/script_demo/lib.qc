# Define the multiplier and the two constants used by compute().
# Load lib.qc before main.q and call compute() in the same program.
# The AOT example uses examples/aot/qo_script_test.sh and a Qore build with qcc.

class Helper {
    int multiply(int a, int b) {
        return a * b;
    }
}

# Cross-.qo runtime-evaluated class constant — exercises the
# QORE_AOT_FEAT_CONST_PENDING deserializer path.  The init expression
# is non-literal so the parser cannot fold it at compile time; the
# serialized shell carries a pending-init flag, and the deserializer
# installs a RuntimeConstantRefNode so main.q's reference defers
# evaluation until the __const_init::Local::Magic init-func runs at
# register time.
class Local {
    public {
        const Magic = sprintf("%d", 42).toInt();
    }
}

# Cross-.qo runtime-evaluated namespace constant — same story for
# top-level constants.  The sprintf+toInt idiom forces non-literal
# init so the parser can't fold it.
namespace LibConsts {
    const Answer = sprintf("%d", 42).toInt();
}
