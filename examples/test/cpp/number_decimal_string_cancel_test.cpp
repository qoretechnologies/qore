// Deterministic check of QoreNumberNode::getDecimalString() rollback on error and DBI_concat_numeric()
// cancellation deferral (issue #10157):
//   g++ -std=c++20 -Iinclude -I<build>/include test/cpp/number_decimal_string_cancel_test.cpp -o <build>/number_decimal_string_cancel_test -L<build> -lqore
//   LD_LIBRARY_PATH=<build> <build>/number_decimal_string_cancel_test
#include <qore/Qore.h>
#include <qore/DBI.h>

#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
    qore_init(QL_MIT, nullptr, false, QLO_DISABLE_SIGNAL_HANDLING);
    {
        ExceptionSink xsink;
        SimpleRefHolder<QoreNumberNode> num(new QoreNumberNode("5.00000000000000001"));

        // 1. Normal call appends exact digits
        QoreString ok("prefix:");
        CHECK(num->getDecimalString(ok, 0, -1, &xsink) == 0);
        CHECK(!xsink);
        CHECK(!strcmp(ok.c_str(), "prefix:5.00000000000000001"));

        // 2. Cancelled thread: getDecimalString() returns -1 and leaves str unchanged (truncated back to start)
        int tid = q_gettid();
        qore_cancel_thread(tid, "deterministic-cancel-test");

        QoreString cancelled("prefix:");
        int rc = num->getDecimalString(cancelled, 0, -1, &xsink);
        CHECK(rc == -1);
        CHECK(xsink);
        CHECK(!strcmp(cancelled.c_str(), "prefix:"));
        xsink.clear();

        // 3. On the same cancelled thread, DBI_concat_numeric() defers cancellation and appends the exact digits
        QoreString dbi_out("prefix:");
        DBI_concat_numeric(&dbi_out, *num);
        CHECK(!strcmp(dbi_out.c_str(), "prefix:5.00000000000000001"));

        qore_clear_thread_cancel();
    }
    qore_cleanup();
    if (failures) {
        printf("FAILED (%d failures)\n", failures);
        return 1;
    }
    printf("PASS number_decimal_string_cancel_test\n");
    return 0;
}
