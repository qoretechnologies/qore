# Check the forwarded arguments and the counter initialized by Base.
# Load Base.qc, Mid.qc, Top.qc and main.q in order and call batch_test().
# The AOT example uses examples/aot/qo_batch_inherit_test.sh and a Qore build with qcc.

%modern

sub batch_test() {
    list<string> av = ("alpha", "beta");
    BatchInherit::Top t(\av);

    # (a) Ctor-args delegation — if any BCA in the chain was lost
    # at commit time, base_argv would be NOTHING or not populated.
    if (t.base_argv != ("alpha", "beta")) {
        throw "BATCH-INHERIT-TEST", sprintf(
            "ctor-args delegation lost: base_argv=%y", t.base_argv);
    }

    # (b) Inherited member init — if importInheritedMembers
    # missed `counter`, `counter.inc()` in Base::constructor
    # would have raised <nothing>::inc().  Reaching here means
    # the member default ran; `getCount()` confirms inc() fired.
    int count = t.counter.getCount();
    if (count != 1) {
        throw "BATCH-INHERIT-TEST", sprintf(
            "counter not incremented: expected 1, got %d", count);
    }

    printf("batch-inherit-test: OK (argv=%y, counter=%d)\n",
        t.base_argv, count);
}
