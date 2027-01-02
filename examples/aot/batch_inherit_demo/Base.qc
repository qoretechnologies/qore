# Save the constructor arguments and increment an inherited counter.
# Load Base.qc, Mid.qc, Top.qc and main.q in order and call batch_test().
# The AOT example uses examples/aot/qo_batch_inherit_test.sh and a Qore build with qcc.

public namespace BatchInherit {
    public class Base {
        public {
            # Class-typed member with default — exercises the
            # importInheritedMembers cross-session path.
            Counter counter();

            # Populated by the ctor via reference — exercises the
            # cross-session ctor-args delegation path.
            list<string> base_argv;
        }

        constructor(reference<list<string>> p_argv) {
            base_argv = p_argv;
            # If `counter` is NOTHING (member init failed), this
            # raises `<nothing>::inc()`.
            counter.inc();
        }
    }
}
