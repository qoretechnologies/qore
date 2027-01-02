# Forward the constructor arguments from Mid to Base by reference.
# Load Base.qc, Mid.qc, Top.qc and main.q in order and call batch_test().
# The AOT example uses examples/aot/qo_batch_inherit_test.sh and a Qore build with qcc.

public namespace BatchInherit {
    public class Mid inherits Base {
        constructor(reference<list<string>> p_argv) : Base(\p_argv) {
        }
    }
}
