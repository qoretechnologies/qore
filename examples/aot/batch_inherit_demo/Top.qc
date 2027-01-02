# Pass the argument list through Mid to Base without copying it.
# Load Base.qc, Mid.qc, Top.qc and main.q in order and call batch_test().
# The AOT example uses examples/aot/qo_batch_inherit_test.sh and a Qore build with qcc.

public namespace BatchInherit {
    public class Top inherits Mid {
        constructor(reference<list<string>> p_argv) : Mid(\p_argv) {
        }
    }
}
