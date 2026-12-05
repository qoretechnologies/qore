/* Copyright (C) 2026 Qore Technologies, s.r.o.
 *
 * Reproduces, with no Qore code and no libmongoc, the leak that the suppression
 * libsasl2-2.1.28-gs2-client-plugin-table in examples/test/valgrind.supp covers (qore#8556): one client init/done
 * cycle of Cyrus SASL 2.1.28, the calls that mongoc_init() and mongoc_cleanup() make for the mongodb module.
 */
#include <stdio.h>
#include <sasl/sasl.h>

int main(void) {
    int rc = sasl_client_init(NULL);
    if (rc != SASL_OK) {
        fprintf(stderr, "sasl_client_init(): %s\n", sasl_errstring(rc, NULL, NULL));
        return 1;
    }
    sasl_client_done();
    return 0;
}
