/* qore#6714: exercise the Oracle client directly, without linking libqore or its driver. */
#include <oci.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *service = getenv("OCI_TEST_SERVICE");
    const char *user = getenv("OCI_TEST_USER");
    const char *password = getenv("OCI_TEST_PASSWORD");
    OCIEnv *env = NULL;
    OCIError *err = NULL;
    OCISvcCtx *svc = NULL;
    int result = 1;

    if (!service || !user || !password) {
        fputs("Set OCI_TEST_SERVICE, OCI_TEST_USER and OCI_TEST_PASSWORD.\n", stderr);
        return 2;
    }
    if (OCIEnvCreate(&env, OCI_THREADED | OCI_OBJECT | OCI_EVENTS | OCI_NO_UCB,
            NULL, NULL, NULL, NULL, 0, NULL) != OCI_SUCCESS) {
        return 1;
    }
    if (OCIHandleAlloc(env, (void **)&err, OCI_HTYPE_ERROR, 0, NULL) == OCI_SUCCESS) {
        /* A later logon also exercises the client's cached protocol selection. */
        for (unsigned i = 0; i < 3; ++i) {
            sword status = OCILogon2(env, err, &svc, (const OraText *)user, strlen(user),
                (const OraText *)password, strlen(password), (const OraText *)service, strlen(service), OCI_DEFAULT);
            if (status == OCI_SUCCESS || status == OCI_SUCCESS_WITH_INFO) {
                result = OCILogoff(svc, err) != OCI_SUCCESS;
            } else {
                result = 1;
                sb4 code = 0;
                OraText message[512];
                OCIErrorGet(err, 1, NULL, &code, message, sizeof(message), OCI_HTYPE_ERROR);
                fprintf(stderr, "OCI logon failed (ORA-%05d)\n", (int)code);
            }
            if (result) {
                break;
            }
        }
        if (OCIHandleFree(err, OCI_HTYPE_ERROR) != OCI_SUCCESS) {
            result = 1;
        }
    }
    if (OCIHandleFree(env, OCI_HTYPE_ENV) != OCI_SUCCESS) {
        result = 1;
    }
    return result;
}
