# Memcheck with Oracle Instant Client 23

On Linux x86-64, opening an Oracle connection can produce Memcheck reports in the client's configuration and network code. The bundled OpenSSL legacy provider also leaves allocations behind during initialization and teardown. The suppression file matches the observed call chains. For leak records it accepts only the definite and indirect leak kinds. [Qore issue #6714](https://github.com/qoretechnologies/qore/issues/6714)

With an Oracle connection configured in `QORE_DB_CONNSTR_ORACLE` or `QORE_DB_CONNSTR`, `run_tests.sh` includes the Oracle suppressions in `VALGRIND_OPTS` for the Valgrind processes its tests start. For a manual run from the source root, use the same options. The longer stacks and retained debug information let Memcheck identify the Oracle frames after the client unloads its legacy provider.

```sh
QORE_PCRE2_NO_JIT=1 valgrind --fair-sched=yes --keep-debuginfo=yes --num-callers=36 \
    --suppressions=examples/test/valgrind-oracle-ic23.supp \
    --leak-check=full --show-leak-kinds=definite,indirect \
    --errors-for-leak-kinds=definite,indirect --error-exitcode=97 \
    qore -b examples/test/qore/classes/SQLStatement/SQLStatement.qtest
```

## Checking a client version

The standalone program opens and closes three successive OCI connections without linking Qore. Set `OCI_TEST_USER`, `OCI_TEST_PASSWORD` and `OCI_TEST_SERVICE` for an isolated test account. The service can be an Easy Connect name such as `localhost:1521/FREEPDB1`. Set `IC_DIR` to the Instant Client installation containing the shared libraries and SDK headers.

```sh
cc -I"$IC_DIR/sdk/include" examples/test/valgrind-repro/oracle-ic23/open.c \
    -L"$IC_DIR" -Wl,-rpath,"$IC_DIR" -lclntsh -o ./qore-oci-open
VALGRIND_OPTS= valgrind --keep-debuginfo=yes --num-callers=36 \
    --leak-check=full --show-leak-kinds=definite,indirect ./qore-oci-open
```

Repeat with an unresolved TNS alias to cover the client's name-resolution path. Compare reports from the Qore test with those from the standalone program on the same client version before extending a suppression. With the file enabled, use Valgrind’s `-s` option to list the matched rules. The successful and unresolved-alias OCI runs together exercised all 40 rules on the tested build. OCI-only reports absent from the Qore runs remain visible.

On Instant Client 23.26.2 with Valgrind 3.26.0, a Qore open, query and close against FREEPDB1 produced 452 errors in 116 contexts. The same run with the suppressions reported zero errors and zero definitely or indirectly lost bytes. The SQLStatement suite also passed all 10 assertions in both AST and IR modes with zero Memcheck errors. As a control, discarding the owned buffer returned by `QoreString::giveBuffer()` in a separate program still reported 64 bytes definitely lost in the Qore string allocation. The counts depend on the client build and connection configuration.
