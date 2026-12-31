# Running the Qore tests

`./run_tests.sh` in the root of the source tree runs the tests in this directory; `./run_tests.sh -d qlib/Mime` runs
those of one subdirectory, and `./run_tests.sh -h` shows all options.  The commands below are for the root of the source
tree.

## Test Environment Notes

A test that exceeds its time limit (`TEST_TIMEOUT`, or the test's own
`# test-timeout:` budget) is first sent `SIGUSR1` if the signal cannot end it: a
QUnit test then prints the call stacks of all its threads.  Once it has printed
them or `QORE_TEST_STACK_DUMP_WAIT` seconds (default 30) have passed, the test is
aborted (`SIGABRT`), so that it dumps core.  A test that does not handle
`SIGUSR1`, such as one that hangs before QUnit has installed its handler, or one
run with signal handling disabled (`-b` in `QORE_TEST_OPTS`), is aborted at once:
`SIGUSR1` would end it without a core dump.  QUnit reports through the
watchdog's event FIFO that it has installed its handler; on Linux, a test whose
threads all block `SIGUSR1`, or that catches it with a signal handler
(`/proc/<pid>/task/*/status`), is sent it as well.

`run_tests.sh` watches each test through an event FIFO in a directory of its
own (made with `mktemp -d` in `TMPDIR`), so several runners can share a source
tree.  If the watchdog cannot use its FIFO, it prints `WATCHDOG ERROR` and the
test is run with a plain time limit; the test's own result is kept, but the run
fails as a harness error, and the summary lists the test under "Harness errors".

After each test, `run_tests.sh` kills the processes the test left running via a
per-test helper (`python3 -I -S`) that isolates each test in a process group of
its own without ever reading foreign `/proc/*/environ` or running `ps -E`: on
Linux it sets `PR_SET_CHILD_SUBREAPER` and `PR_SET_PDEATHSIG` so even
double-forked `setsid()` / `env -i` orphans are adopted, listed by PID and
`comm`, killed, and reaped before the helper exits; on macOS it watches the
runner shell with `kqueue` `NOTE_EXIT` and cleans up the test's process group
and descendants (a process on macOS that leaves both its process group and the
test's process tree cannot be detected because macOS has no subreaper).  Timed
runs (`-t`) bypass the per-test helper and have weaker escaped-process
detection.  A runner ended by `SIGHUP`, `SIGINT` or `SIGTERM` stops the test's
watchdog, kills what the test left, sends the test the signal (`SIGTERM` for
`SIGINT`), waits up to `QORE_TEST_INTERRUPT_WAIT` seconds (default 10) for it
before it kills it, removes its files and then ends by the signal itself.  A
parallel run (`QORE_TEST_JOBS`) does this for each test that runs, prints their
output, and then ends by the signal.

A test that ends by itself fails if a process that it started crashed: a core
dump that holds the test's `QORE_TEST_PROCESS_MARK` (used only for core dump
matching, never for scanning live processes) is reported with its stacks
(`backtrace-<test>-child.txt` in `CORE_DIR`) and kept there.  Without it, a crash
at the end of a program that had done its work is not seen by a test that checks
only the work, or the status of a pipeline (that of its last command).  Start a
process that crashes on purpose with `ulimit -c 0`.  Crashes are found only where
the system writes core dumps to one of the directories that the runner searches.

When running tests or tools that load the `jni` module in the same process as
other native runtimes that use synchronous signals, such as V8 or Python, set up
the JVM signal-chaining library in the environment before starting `qore`. On
Linux JVMs that provide `libjsig.so`, this normally means exporting
`LD_PRELOAD=/path/to/libjvm/server/libjsig.so${LD_PRELOAD:+:$LD_PRELOAD}` from
the host or CI environment.

## IR Smoke + Valgrind

Run the IR smoke test under Valgrind with signal handling disabled:

```
cmake --build build --target qore-ir-smoke -- -j1
QORE_VALGRIND=1 valgrind --fair-sched=yes --leak-check=full --show-leak-kinds=all --error-exitcode=1 ./build/qore-ir-smoke
```

If Valgrind headers are available, `test/ir/ir_smoke.cpp` also detects Valgrind via
`RUNNING_ON_VALGRIND`; otherwise set `QORE_VALGRIND=1` to force signal handling off.

Note: the IR smoke test includes statement-lowering coverage (if/else, while, for, returns) and
expects a valid `QoreProgram` context when constructing statement nodes.

To print IR dumps during the smoke test, set `QORE_IR_SMOKE_PRINT=1`.

For Qore CLI scripts under Valgrind, always disable signals with `qore -b`:

```
valgrind --fair-sched=yes --leak-check=full --show-leak-kinds=all --error-exitcode=1 qore -b script.q
```

Qore disables PCRE2 regular-expression JIT automatically under any Valgrind tool (using the PCRE2 interpreter instead).
The JIT code scans a subject 16 bytes at a time from an aligned address, so it also reads the bytes after the end of the
string that are still in its buffer, and ignores any match found there.  Those bytes are allocated but never written,
so on distribution PCRE2 builds without `--enable-valgrind`, Valgrind reports "Conditional jump or move depends on
uninitialised value(s)" in code without a name (shown as `???`), with the string's allocation as the origin.  The report
cannot be suppressed precisely because the JIT code belongs to no object, and a suppression of unnamed code would also
hide errors in code generated by the Qore LLVM JIT.  Set `QORE_PCRE2_NO_JIT=0` to force PCRE2 JIT on under Valgrind
(for example, against a PCRE2 built with `--enable-valgrind`), or `QORE_PCRE2_NO_JIT=1` to force the interpreter
explicitly.

### Running Oracle database tests

Live tests using the native Oracle driver skip when `QORE_DB_CONNSTR_ORACLE` is unset.
To run them, use a fresh Oracle Free container on the same host as the test runner.
The following Bash example runs one SqlUtil suite from the repository root with the
Qore `oracle` module installed. It generates passwords for this run, binds a free
loopback port, and removes the container and its anonymous volumes on exit.

```bash
(
    set -e
    export ORACLE_PASSWORD="A1$(openssl rand -hex 12)"
    export APP_USER=omq APP_USER_PASSWORD="B2$(openssl rand -hex 12)"
    container=$(podman run -d -p 127.0.0.1::1521 \
        -e ORACLE_PASSWORD -e APP_USER -e APP_USER_PASSWORD \
        docker.io/gvenzl/oracle-free:slim-faststart)
    trap 'podman rm -f --volumes "$container" >/dev/null' EXIT

    deadline=$((SECONDS + 600))
    until podman logs "$container" 2>&1 | grep -Fq 'DATABASE IS READY TO USE'; do
        if [[ $(podman inspect --format '{{.State.Running}}' "$container") != true || $SECONDS -ge $deadline ]]; then
            echo 'Oracle failed to become ready' >&2
            exit 1
        fi
        sleep 2
    done
    endpoint=$(podman port "$container" 1521/tcp)
    export QORE_DB_CONNSTR_ORACLE="oracle:omq/${APP_USER_PASSWORD}@FREEPDB1%127.0.0.1:${endpoint##*:}"
    export QORE_DB_CONNSTR_ORACLE_SYS="oracle:system/${ORACLE_PASSWORD}@FREEPDB1%127.0.0.1:${endpoint##*:}"
    ./run_tests.sh examples/test/qlib/SqlUtil/OracleSqlUtil.qtest
)
```

`QORE_DB_CONNSTR_ORACLE_SYS` lets SqlUtil create and drop a schema for the run.

### Exec-mode smoke coverage

The exec-mode smoke tests in `examples/test/ir/IRExecMode.qtest` and
`examples/test/ir/IRExecModeSmoke.qtest` exercise `--exec-mode=ir` with fallback
warnings, structured control flow, try/catch unwinding, and maybe-NOTHING tests.
Run them under Valgrind the same way you run other CLI scripts:

```
QORE_VALGRIND=1 valgrind --fair-sched=yes --leak-check=full --show-leak-kinds=all --error-exitcode=1 \
    ./build/qore -b examples/test/ir/IRExecMode.qtest
QORE_VALGRIND=1 valgrind --fair-sched=yes --leak-check=full --show-leak-kinds=all --error-exitcode=1 \
    ./build/qore -b examples/test/ir/IRExecModeSmoke.qtest
```
