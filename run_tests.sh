#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.

print_usage () {
  echo "Usage: run_tests.sh [OPTIONS] [TEST...]"
  echo "Run qore tests: the given test files, or else the tests in the test directories."
  echo
  echo "  -d <dir>   Run only specified tests (as found in $BASE_TEST_PATH)."
  echo "  -j         Use --format=junit option for the tests, making them print JUnit output."
  echo "  -l         List the tests that would run (after the selection and the shard), one per line, and exit."
  echo "  -E         Exclude performance/stress tests (matched by *Perf* or PipelineMemory pattern)."
  echo "  -P         Run only performance/stress tests, and the tests that check a release build"
  echo "             ('# test-release-build: <why>')."
  echo "  -t         Measure execution time of the tests."
  echo "  -v         Use --format=plain option for the tests, making them print one statement per each test case."
  echo
  echo "Environment variables:"
  echo "  QORE_TEST_DEBUG          Pass --enable-debug by default so @assert() runs. Set to 0 to omit the"
  echo "                           default option. Explicit options in QORE_TEST_OPTS still apply."
  echo "  QORE_TEST_OPTS           Additional options to pass to qore (e.g., '-penable-debug')."
  echo "  QORE_TEST_DIRS           Space-separated test directories (as found in $BASE_TEST_PATH) to run when no"
  echo "                           -d option is given (e.g., 'qore/misc qore/vars'); default: all tests."
  echo "  QORE_TEST_EXTRA_DIRS     Space-separated directories outside $BASE_TEST_PATH (relative to the current"
  echo "                           directory or absolute) whose tests are run as well (e.g., 'modules/ml/test');"
  echo "                           the tests of the binary modules in ./modules are run only when named here."
  echo "  TEST_TIMEOUT             Seconds a single test may run before it is killed (default: 300); a test"
  echo "                           declares its own budget with a '# test-timeout: <seconds>' comment.  A test"
  echo "                           that exceeds it is first sent SIGUSR1 if it handles it (QUnit tests print the"
  echo "                           call stacks of their threads), then aborted (SIGABRT), so that it dumps core;"
  echo "                           a test that does not handle SIGUSR1, or one run with signal handling disabled"
  echo "                           (-b in QORE_TEST_OPTS), is aborted at once.  On Linux, the state, CPU time and"
  echo "                           kernel wait channel of each of its threads are printed when it exceeds it and"
  echo "                           again before it is aborted, with /proc/pressure and the cgroup's cpu.stat and"
  echo "                           memory.events; if the CPU pressure of the last 5 minutes (the \"some\" line,"
  echo "                           avg300) was 50% or more, it says that the machine was CPU-starved and the"
  echo "                           timeout is probably not a hang (qore#7353).  Before any signal, the native"
  echo "                           call stacks of all threads of"
  echo "                           every other process of the test (those that descend from it, and those it"
  echo "                           started that were adopted: adopted by the per-test subreaper helper on"
  echo "                           Linux, in its process group elsewhere) are printed, each with its process"
  echo "                           ID and name (comm; plus script basename for qore; gdb or eu-stack on Linux,"
  echo "                           sample or lldb on macOS; see QORE_TEST_STACK_TOOLS).  Where /proc is"
  echo "                           available, the state of each child thread is printed before capture."
  echo "                           On Linux with Python 3 this includes up to 4096 bytes from the end of a"
  echo "                           private ExecModeHarness stderr file.  Each test runs under a per-test"
  echo "                           helper (python3; falls back to perl or setsid with a notice) in a process"
  echo "                           group of its own: on Linux the helper enables PR_SET_CHILD_SUBREAPER and"
  echo "                           PR_SET_PDEATHSIG so escaped/orphaned processes are adopted, reported, killed,"
  echo "                           and reaped before the helper exits, and killing either the runner shell or"
  echo "                           the helper terminates the test.  On macOS there is no subreaper adoption"
  echo "                           (PR_SET_CHILD_SUBREAPER is Linux-only), so processes that leave both the"
  echo "                           test's process group and parent tree (e.g. setsid() double-fork) cannot"
  echo "                           be adopted or tracked, and killing the helper itself with SIGKILL cannot"
  echo "                           terminate the test (parent-shell death is still detected via kqueue"
  echo "                           NOTE_EXIT).  In a run from a terminal, the test is then a background"
  echo "                           process group: with 'stty tostop', or if it changes the terminal's attributes,"
  echo "                           it is stopped by SIGTTOU."
  echo "  QORE_TEST_CGROUP         The cgroup directory whose cpu.stat and memory.events are printed then (default:"
  echo "                           the test's cgroup v2 directory under /sys/fs/cgroup). When set, limit parallel"
  echo "                           tests to four when less than 1536 MiB remains under memory.max, and print"
  echo "                           the \"anon\" memory of memory.stat after each test."
  echo "  QORE_TEST_UNHANDLED      'report' (default) lists unhandled Qore exceptions from successful tests at"
  echo "                           the end. 'fail' also fails those tests. 'off' disables the check."
  echo "                           See examples/test/runner/unhandled-known.tsv for exceptions printed on purpose."
  echo "  QORE_TEST_TMP_LEAKS      'report' (the default), 'fail' or 'off': each test gets a temporary directory of"
  echo "                           its own as TMPDIR, and what it leaves there is removed and reported as a warning,"
  echo "                           or fails the test ('fail', as in CI) unless the test is listed in"
  echo "                           examples/test/runner/tmp-leak-known.txt; 'off' (or empty) gives tests the run's"
  echo "                           TMPDIR (qore#7817, qore#7823)."
  echo "  QORE_TEST_STACK_DUMP_WAIT"
  echo "                           Seconds to wait for those stacks before the test is ended (default: 30)."
  echo "  QORE_TEST_STACK_TOOLS    The tools that capture the native call stacks of the test's other"
  echo "                           processes, tried in order until one succeeds (default: 'gdb eu-stack' on"
  echo "                           Linux, 'sample lldb' on macOS); another command is run as '<command> <pid>'."
  echo "  QORE_TEST_STACK_CAPTURE_WAIT"
  echo "                           Seconds a capture of one process may take before it is killed (default: 30;"
  echo "                           a whole number, at least 1)."
  echo "  QORE_TEST_STACK_CAPTURE_TOTAL"
  echo "                           Seconds all the captures of a test may take together (default: 120; a whole"
  echo "                           number, at least 1)."
  echo "  QORE_TEST_INTERRUPT_WAIT Seconds a test may take to end after a signal ends the run (default: 10); it is"
  echo "                           killed then."
  echo "  CI_NODE_INDEX            Shard index (1-based) for parallel test execution."
  echo "  CI_NODE_TOTAL            Total number of shards for parallel test execution; the shards are balanced by"
  echo "                           the durations of the tests in examples/test/docker_test/test-durations.tsv."
  echo "  QORE_TEST_DURATION_PROFILE"
  echo "                           The column of test-durations.tsv used (default: CI_JOB_NAME without its shard)."
  echo "  QORE_TEST_DURATIONS_FILE The durations file (default: examples/test/docker_test/test-durations.tsv)."
  echo "  QORE_TEST_TIME_BINS      The time programs that -t tries, in order (default: time, /usr/bin/time,"
  echo "                           /bin/time and the one in PATH); set it empty to use none, so that the shell's time"
  echo "                           keyword is used if the shell has one (tests of the runner use it to be independent of"
  echo "                           the host)."
  echo "  QORE_EXCLUDE_PERF_TESTS  Set to '1' to exclude performance tests (same as -E)."
  echo "  QORE_PERF_TESTS_ONLY    Set to '1' to run only performance tests (same as -P), and the tests that"
  echo "                           declare '# test-release-build: <why>', which check a release build (the CI"
  echo "                           test jobs test a debug build, except for test-alpine-arm64; the performance job a"
  echo "                           release build)."
  echo "  QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN"
  echo "                           Set to '1' to leave out the tests that declare '# test-exec-mode: children'"
  echo "                           (needs --exec-mode in QORE_TEST_OPTS): their child processes set their own"
  echo "                           execution mode or run in the default mode, so a run in the default mode makes"
  echo "                           the same checks."
  echo "  QORE_TEST_PLATFORM_SUBSET"
  echo "                           Set to 'macos' to run only the tests that declare '# test-platform: macos - <why>'"
  echo "                           (the macOS CI job sets it): the tests whose checks depend on the platform."
  echo "  QCC                      Tests use the first nonempty override in this order: QCC, QORE_QCC,"
  echo "                           QORE_QCC_EXECUTABLE, QCC_BIN. Without an override, a configured build uses"
  echo "                           its sibling qcc; outside a configured build, tests can also search PATH. On macOS,"
  echo "                           a run with a build refuses a qore or a qcc that loads a libqore other than the"
  echo "                           build's, or that cannot be checked (not a Mach-O program) (#7029)."
  echo "  QORE_LIBDIR              The directory of the build's libqore, if set: qcc links the tests' programs with"
  echo "                           the libqore there; the run refuses another directory (#7029)."
  echo "  QORE_TEST_QMOD_DIR       Directory with AOT qmods to prefer before ./qlib."
  echo "  QORE_TEST_SOURCE_MODULES Set to '1' to ignore the default build qmod directory."
  echo "  QORE_TEST_ALLOW_BUILD_MISMATCH"
  echo "                           Set to '1' to run the tests although the build does not match the tree; the run"
  echo "                           says so.  Before anything runs, the commit that the build was made from (qore"
  echo "                           --version's git hash) must be in the tree's repository, and the files the build is"
  echo "                           made from (lib/, include/, qlib/, modules/, cmake/, the C and C++ sources and CMake"
  echo "                           files) must not differ from it, unless the build, configured from this tree, is"
  echo "                           newer than them; changes to tests are allowed.  A tree without git needs"
  echo "                           .git-archive-revision naming the build's commit.  The qcc and the .qmod files the"
  echo "                           tests use must come from the same build.  Otherwise the run ends with a MISMATCH"
  echo "                           error naming both commits and the first files that differ.  The files' times"
  echo "                           do not show a configure without a build, a removed file that was not built"
  echo "                           since, or an include/ header that a module was built with but libqore was not;"
  echo "                           ccache's hard_link or file_clone can make a built change look older (see the"
  echo "                           comment of check_build() in run_tests.sh)."
  echo "  QORE_MODULE_DIR_ONLY     Configured builds use QORE_EXTERNAL_MODULE_DIRS from CMake after the build and"
  echo "                           source paths. Set QORE_MODULE_DIR_ONLY (even to an empty value) to use the"
  echo "                           external paths in QORE_MODULE_DIR instead. Older builds keep in-tree caller paths."
  echo "  QORE_TEST_ALLOW_EXTERNAL_INCLUDES"
  echo "                           Set to 1 to preserve QORE_INCLUDE_DIR entries outside the source and build trees."
  echo "  QORE_TEST_BUILD_JOBS     Jobs a test that builds a CMake project runs (default: the number of CPUs, at"
  echo "                           least 2), e.g. examples/test/ir/CMakeBuildHelpers*.qtest."
  echo "  QORE_TEST_PRESERVE_PROVIDER_ENV"
  echo "                           Set to '1' to preserve external provider discovery env vars."
  echo "  QORE_TEST_STRICT_CTYPE   Set to '1' on Linux to compile examples/test/runner/strict_ctype.c and preload it"
  echo "                           via LD_PRELOAD so any out-of-domain ctype call (negative plain char) aborts."
}

err_multiple_format_opts() {
  echo "Multiple formatting options can't be used at the same time." >&2
  print_usage
  exit 1
}

BASE_TEST_PATH="./examples/test"
MEASURE_TIME=0
PRINT_TEXT=1
TEST_DIRS=""
TEST_OUTPUT_FORMAT=""
PERF_EXCLUDE=0
PERF_ONLY=0
LIST_TESTS=0

# Support environment variables for CI integration
if [ "${QORE_EXCLUDE_PERF_TESTS}" = "1" ]; then
    PERF_EXCLUDE=1
fi
if [ "${QORE_PERF_TESTS_ONLY}" = "1" ]; then
    PERF_ONLY=1
fi

if [ "$QORE_TEST_DEBUG" != 0 ]; then
    QORE_TEST_OPTS="--enable-debug${QORE_TEST_OPTS:+ $QORE_TEST_OPTS}"
fi
test_debug=disabled
previous_opt=
for opt in $QORE_TEST_OPTS; do
    case "$opt" in
        --enable-debug|-G|-penable-debug|-p=enable-debug|--set-parse-option=enable-debug)
            test_debug=enabled ;;
        enable-debug|=enable-debug)
            case "$previous_opt" in
                -p|--set-parse-option) test_debug=enabled ;;
            esac ;;
    esac
    previous_opt=$opt
done

while getopts ":d:jlvtEP" opt; do
    case $opt in
        d)
            TEST_DIRS="$TEST_DIRS $BASE_TEST_PATH/$OPTARG"
            ;;
        j)
            if [ -n "$TEST_OUTPUT_FORMAT" ]; then
                err_multiple_format_opts
            else
                TEST_OUTPUT_FORMAT="--format=junit"
                PRINT_TEXT=0
            fi
            ;;
        v)
            if [ -n "$TEST_OUTPUT_FORMAT" ]; then
                err_multiple_format_opts
            else
                TEST_OUTPUT_FORMAT="-v"
            fi
            ;;
        l)
            LIST_TESTS=1
            ;;
        t)
            MEASURE_TIME=1
            ;;
        E)
            PERF_EXCLUDE=1
            ;;
        P)
            PERF_ONLY=1
            ;;
        \?)
            echo "Unknown option: -$OPTARG" >&2
            print_usage
            exit 1
            ;;
        :)
            echo "Option -$OPTARG requires an argument." >&2
            print_usage
            exit 1
            ;;
    esac
done

shift `expr $OPTIND - 1`
# the test files given as arguments, instead of the tests in the test directories
TEST_FILES=""
for test in "$@"; do
    case "$test" in
        *" "*|*"	"*)
            echo "ERROR: a test path cannot contain spaces: '$test'" >&2
            exit 1
            ;;
    esac
    if [ ! -f "$test" ]; then
        echo "ERROR: test '$test' is not a file" >&2
        exit 1
    fi
    TEST_FILES="$TEST_FILES $test"
done

if [ $PERF_EXCLUDE -eq 1 ] && [ $PERF_ONLY -eq 1 ]; then
    echo "Cannot use -E and -P together." >&2
    exit 1
fi

# Test dirs can also be given in the environment, for CI jobs that run a subset of the tests
if [ -z "$TEST_DIRS" ] && [ -n "$QORE_TEST_DIRS" ]; then
    for dir in $QORE_TEST_DIRS; do
        if [ ! -d "$BASE_TEST_PATH/$dir" ]; then
            echo "ERROR: QORE_TEST_DIRS entry '$dir' is not a directory in $BASE_TEST_PATH" >&2
            exit 1
        fi
        TEST_DIRS="$TEST_DIRS $BASE_TEST_PATH/$dir"
    done
fi

# If no test dirs were specified, run all the tests
if [ -z "$TEST_DIRS" ]; then
    TEST_DIRS="$BASE_TEST_PATH"
fi

# Tests outside the test directory, such as those of the binary modules (modules/*/test), are run when named, so
# that the default set of tests stays the same
for dir in $QORE_TEST_EXTRA_DIRS; do
    if [ ! -d "$dir" ]; then
        echo "ERROR: QORE_TEST_EXTRA_DIRS entry '$dir' is not a directory" >&2
        exit 1
    fi
    TEST_DIRS="$TEST_DIRS $dir"
done

# Search for tests in the test directory.
if [ -n "$TEST_FILES" ]; then
    TESTS=$TEST_FILES
else
    TESTS=`find $TEST_DIRS -name "*.qtest" | sort`
fi
FAILED_TESTS=""

# Helper: check if a test matches the perf/stress test pattern
is_perf_test() {
    # the file name, without a subshell for each of the 2000 tests
    case "${1##*/}" in
        *Perf*|PipelineMemory.qtest) return 0 ;;
        *) return 1 ;;
    esac
}

# Filter perf tests if requested
if [ $PERF_EXCLUDE -eq 1 ]; then
    FILTERED=""
    for test in $TESTS; do
        if ! is_perf_test "$test"; then
            FILTERED="$FILTERED $test"
        fi
    done
    TESTS="$FILTERED"
elif [ $PERF_ONLY -eq 1 ]; then
    # with the performance tests, the tests that check a release build (a "# test-release-build: <why>" line, such as
    # the stack budgets of qore/stack/recursion-frame-budget.qtest): the performance job tests CI's x86_64 release
    # build, as the test jobs test a debug build (except for test-alpine-arm64, the aarch64 musl Release build,
    # qore#8725), and these tests run there too (issue #6540)
    RELEASE_BUILD_TESTS=""
    if [ -n "$TESTS" ]; then
        # the form that examples/test/runner/test_release_build_markers.py accepts: a reason, without leading or
        # trailing white space
        RELEASE_BUILD_TESTS=" "`grep -lE '^# test-release-build: [^[:space:]](.*[^[:space:]])?$' $TESTS | tr '\n' ' '`
    fi
    FILTERED=""
    for test in $TESTS; do
        if is_perf_test "$test"; then
            FILTERED="$FILTERED $test"
            continue
        fi
        case "$RELEASE_BUILD_TESTS" in
            *" $test "*) FILTERED="$FILTERED $test" ;;
        esac
    done
    TESTS="$FILTERED"
fi

# The tests that declare "# test-exec-mode: children" make all their checks in child processes that set their own
# execution mode (--exec-mode) with ExecModeHarness.qm, so the execution mode of the test itself changes nothing they
# check: a run whose tests all get an execution mode (an --exec-mode option in QORE_TEST_OPTS) leaves them out when
# QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN=1, as a run in the default mode runs the same child processes.  A harness test
# with checks of its own declares "# test-exec-mode: parent" and always runs.  A test that does not use the harness
# declares "children" when its checks run in child processes of its own binary started without an execution mode,
# which run in the default mode in every job.
# examples/test/runner/test_exec_mode_markers.py checks the declarations.
if [ "${QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN}" = "1" ]; then
    case " $QORE_TEST_OPTS " in
        *" --exec-mode="*|*" --exec-mode "*) ;;
        *)
            echo "ERROR: QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN=1 needs an --exec-mode option in QORE_TEST_OPTS: the" \
                "tests it leaves out run only in the default execution mode" >&2
            exit 1
            ;;
    esac
    CHILD_MODE_TESTS=""
    if [ -n "$TESTS" ]; then
        CHILD_MODE_TESTS=`grep -l '^# test-exec-mode: children' $TESTS`
    fi
    FILTERED=""
    EXCLUDED_COUNT=0
    for test in $TESTS; do
        case "
$CHILD_MODE_TESTS
" in
            *"
$test
"*) EXCLUDED_COUNT=$(( EXCLUDED_COUNT + 1 )) ;;
            *) FILTERED="$FILTERED $test" ;;
        esac
    done
    TESTS="$FILTERED"
    if [ $LIST_TESTS -eq 0 ]; then
        echo "Left out $EXCLUDED_COUNT tests that declare 'test-exec-mode: children': their child processes set" \
            "their own execution mode and run in the default-mode jobs"
    fi
fi

# A test whose checks depend on the platform (the OS, its C library, file systems, sockets, processes and signals,
# threads, time zones, locales, dynamic loading, the toolchain and linker) declares each platform beside Linux that it
# must also run on, on a line of its own:
#   # test-platform: macos - <why>
# Add a macOS marker to a new test only when it exercises a platform mechanism.
# A run with QORE_TEST_PLATFORM_SUBSET=<platform> runs only the tests that declare that platform; the macOS CI job sets
# it to "macos" (test-macos.sh), as the Linux jobs run every test and so cover the checks that do not depend on the
# platform.  Without QORE_TEST_PLATFORM_SUBSET every test runs and the declarations change nothing.
# examples/test/runner/test_platform_markers.py checks the declarations.
case "${QORE_TEST_PLATFORM_SUBSET}" in
    "") ;;
    macos)
        PLATFORM_TESTS=""
        if [ -n "$TESTS" ]; then
            PLATFORM_TESTS=`grep -l "^# test-platform: ${QORE_TEST_PLATFORM_SUBSET} - " $TESTS`
        fi
        FILTERED=""
        SELECTED_COUNT=0
        ALL_COUNT=0
        for test in $TESTS; do
            ALL_COUNT=$(( ALL_COUNT + 1 ))
            case "
$PLATFORM_TESTS
" in
                *"
$test
"*) SELECTED_COUNT=$(( SELECTED_COUNT + 1 )); FILTERED="$FILTERED $test" ;;
            esac
        done
        TESTS="$FILTERED"
        if [ $LIST_TESTS -eq 0 ]; then
            echo "Selected $SELECTED_COUNT of $ALL_COUNT tests that declare" \
                "'test-platform: ${QORE_TEST_PLATFORM_SUBSET}' (QORE_TEST_PLATFORM_SUBSET): the Linux jobs run the others"
        fi
        ;;
    *)
        echo "ERROR: QORE_TEST_PLATFORM_SUBSET is empty or a platform that tests declare with '# test-platform:'" \
            "(macos): '${QORE_TEST_PLATFORM_SUBSET}'" >&2
        exit 1
        ;;
esac

# The durations of the tests: each CI test job is a column of test-durations.tsv (see update-test-durations.py),
# named by the job without its shard (CI_JOB_NAME "test-alpine-amd64 2/3" reads column test-alpine-amd64), or by
# QORE_TEST_DURATION_PROFILE; another name reads column test-ubuntu-amd64.  A test with no duration counts as the
# median of the others.
TEST_DURATIONS_FILE=${QORE_TEST_DURATIONS_FILE:-$BASE_TEST_PATH/docker_test/test-durations.tsv}
TEST_DURATION_PROFILE=${QORE_TEST_DURATION_PROFILE:-${CI_JOB_NAME% [0-9]*/[0-9]*}}
# the column read: the profile's, else test-ubuntu-amd64; none without a durations file
TEST_DURATION_COLUMN=""
if [ -r "$TEST_DURATIONS_FILE" ]; then
    TEST_DURATION_COLUMN=`awk -F '\t' -v profile="$TEST_DURATION_PROFILE" '
        /^#/ { next }
        $1 == "test" {
            for (i = 2; i <= NF; ++i) {
                if ($i == profile) {
                    found = profile
                }
            }
            print (found != "" ? found : "test-ubuntu-amd64")
            exit
        }' "$TEST_DURATIONS_FILE"`
fi

# Prints "<shard>	<seconds>	<number>	<test>" for each test in TESTS (its number is its place in TESTS), in their
# order (longest first with a second argument), with the shards (1 to the given number)
# that longest-processing-time-first packing gives: the longest test goes to the shard with the least work so far
# (the first such shard on a tie), and tests of the same duration in the order of their names, so that every shard of
# a job computes the same split.  A test counts as at least 0.1 s.
plan_tests() {
    printf '%s\n' $TESTS | awk -v shards="$1" -v order="$2" -v durations="$TEST_DURATIONS_FILE" \
            -v profile="$TEST_DURATION_COLUMN" '
        # sorts idx[lo..hi] by descending duration, then by name
        function before(a, b) {
            return dur[a] > dur[b] || (dur[a] == dur[b] && key[a] < key[b])
        }
        function sort_tests(lo, hi,    i, last, t) {
            if (lo >= hi) {
                return
            }
            t = idx[lo]; idx[lo] = idx[int((lo + hi) / 2)]; idx[int((lo + hi) / 2)] = t
            last = lo
            for (i = lo + 1; i <= hi; ++i) {
                if (before(idx[i], idx[lo])) {
                    ++last
                    t = idx[last]; idx[last] = idx[i]; idx[i] = t
                }
            }
            t = idx[lo]; idx[lo] = idx[last]; idx[last] = t
            sort_tests(lo, last - 1)
            sort_tests(last + 1, hi)
        }
        function sort_values(lo, hi,    i, last, t) {
            if (lo >= hi) {
                return
            }
            t = val[lo]; val[lo] = val[int((lo + hi) / 2)]; val[int((lo + hi) / 2)] = t
            last = lo
            for (i = lo + 1; i <= hi; ++i) {
                if (val[i] < val[lo]) {
                    ++last
                    t = val[last]; val[last] = val[i]; val[i] = t
                }
            }
            t = val[lo]; val[lo] = val[last]; val[last] = t
            sort_values(lo, last - 1)
            sort_values(last + 1, hi)
        }
        BEGIN {
            # the number of tests, a number from the start: an unassigned variable is "" as a subscript
            n = 0
            col = 0
            while ((getline line < durations) > 0) {
                if (line ~ /^#/ || line == "") {
                    continue
                }
                nf = split(line, f, "\t")
                if (f[1] == "test") {
                    for (i = 2; i <= nf; ++i) {
                        if (f[i] == profile) {
                            col = i
                        }
                    }
                    continue
                }
                if (col && f[col] != "" && f[col] != "-") {
                    known[f[1]] = f[col] + 0
                }
            }
        }
        {
            test[n] = $0
            key[n] = $0
            sub(/^\.\//, "", key[n])
            ++n
        }
        END {
            nv = 0
            for (i = 0; i < n; ++i) {
                if (key[i] in known) {
                    val[nv++] = known[key[i]]
                }
            }
            sort_values(0, nv - 1)
            median = nv ? (nv % 2 ? val[int(nv / 2)] : (val[nv / 2 - 1] + val[nv / 2]) / 2) : 1
            # a test takes at least 0.1 s (the durations have that precision), so that the shortest tests are
            # spread over the shards too
            for (i = 0; i < n; ++i) {
                dur[i] = (key[i] in known) ? known[key[i]] : median
                if (dur[i] < 0.1) {
                    dur[i] = 0.1
                }
                idx[i] = i
            }
            sort_tests(0, n - 1)
            for (s = 1; s <= shards; ++s) {
                load[s] = 0
            }
            for (j = 0; j < n; ++j) {
                i = idx[j]
                best = 1
                for (s = 2; s <= shards; ++s) {
                    if (load[s] < load[best]) {
                        best = s
                    }
                }
                shard[i] = best
                load[best] += dur[i]
            }
            for (j = 0; j < n; ++j) {
                i = order ? idx[j] : j
                printf "%d\t%s\t%d\t%s\n", shard[i], dur[i], i + 1, test[i]
            }
        }'
}

# Shard tests for parallel CI execution: GitLab sets CI_NODE_INDEX (1-based) and CI_NODE_TOTAL with parallel: N; the
# shards are balanced by the durations of the tests (see plan_tests())
TEST_PLAN=""
SHARD_SUMMARY_FD=1
if [ $LIST_TESTS -eq 1 ]; then
    SHARD_SUMMARY_FD=2
fi
if [ -n "$CI_NODE_INDEX" ] && [ -n "$CI_NODE_TOTAL" ] && [ "$CI_NODE_TOTAL" -gt 1 ] 2>/dev/null; then
    if [ "$CI_NODE_INDEX" -lt 1 ] 2>/dev/null || [ "$CI_NODE_INDEX" -gt "$CI_NODE_TOTAL" ] 2>/dev/null; then
        echo "ERROR: CI_NODE_INDEX $CI_NODE_INDEX is not a shard of $CI_NODE_TOTAL" >&2
        exit 1
    fi
    TEST_PLAN=`plan_tests "$CI_NODE_TOTAL"`
    TESTS=`printf '%s\n' "$TEST_PLAN" | awk -F '\t' -v shard="$CI_NODE_INDEX" '$1 == shard { print $4 }'`
    # on stderr with -l, which lists only the tests on stdout
    if [ $PRINT_TEXT -eq 1 ]; then
        printf '%s\n' "$TEST_PLAN" | awk -F '\t' -v shard="$CI_NODE_INDEX" -v total="$CI_NODE_TOTAL" \
            -v column="${TEST_DURATION_COLUMN:-no durations file}" '
            { all += $2; if ($1 == shard) { mine += $2; ++n } }
            END { printf "Shard %d/%d selected: %d tests, %.0fs of %.0fs by the durations of %s\n", shard, total, n,
                  mine, all, column }' >&$SHARD_SUMMARY_FD
    fi
fi

TEST_COUNT=`echo $TESTS | wc -w`
TEST_COUNT=`expr $TEST_COUNT + 0`
# -l: the tests that would run, one per line, and nothing else
if [ $LIST_TESTS -eq 1 ]; then
    if [ $TEST_COUNT -eq 0 ]; then
        echo "ERROR: no tests found to run" >&2
        exit 1
    fi
    for test in $TESTS; do
        echo "$test"
    done
    exit 0
fi

QORE=""
QR=""
LIBQORE=""
QORE_IS_BUILD_TREE=0
QORE_LIB_PATH="./lib/.libs:./qlib:$LD_LIBRARY_PATH"

set_qore_build_dir () {
    d="$1"
    if [ ! -f "$d/CMakeCache.txt" ] || [ ! -f "$d/qore" ]; then
        return 1
    fi
    if [ -f "$d/libqore.so" ]; then
        LIBQORE="$d/libqore.so"
    elif [ -f "$d/libqore.dylib" ]; then
        LIBQORE="$d/libqore.dylib"
    else
        return 1
    fi
    QORE="$d/qore"
    QR=""
    QORE_IS_BUILD_TREE=1
    if [ -f "$d/qr" ]; then
        QR="$d/qr"
    fi
    return 0
}

# Allow callers to override binaries (ex: debug build output).
if [ -n "$QORE_BINARY" ]; then
    QORE="$QORE_BINARY"
    QORE_DIR=`dirname "$QORE"`
    if [ -f "$QORE_DIR/libqore.so" ]; then
        LIBQORE="$QORE_DIR/libqore.so"
    elif [ -f "$QORE_DIR/libqore.dylib" ]; then
        LIBQORE="$QORE_DIR/libqore.dylib"
    fi
    if [ -f "$QORE_DIR/CMakeCache.txt" ]; then
        QORE_IS_BUILD_TREE=1
    fi
    if [ -f "$QORE_DIR/qr" ]; then
        QR="$QORE_DIR/qr"
    fi
fi

# Allow explicit override for libqore if needed.
if [ -n "$LIBQORE_BINARY" ]; then
    LIBQORE="$LIBQORE_BINARY"
fi

# Test that qore is built (CMake only, autotools no longer supported).
if [ -z "$QORE" ]; then
    if [ -d "build" ]; then
        set_qore_build_dir "build"
    fi
fi
if [ -z "$QORE" ]; then
    for D in `ls -d */`; do
        d=`echo ${D%%/}`
        if [ "$d" = "build" ]; then
            continue
        fi
        if set_qore_build_dir "$d"; then
            break
        fi
    done
fi

if [ -n "$QORE_BINARY" ] && [ -z "$LIBQORE" ]; then
    # a QORE_BINARY that is a wrapper script (or an installed qore) has no libqore next to it
    echo "QORE_BINARY=$QORE_BINARY has no libqore next to it; set LIBQORE_BINARY=<build>/libqore.so when" \
        "QORE_BINARY is a wrapper. Exiting."
    exit 1
fi
if [ -z "$QORE" ] || [ -z "$LIBQORE" ]; then
    echo "Qore is not built. Exiting."
    exit 1
fi

if [ ! -f "$LIBQORE" ]; then
    # a libqore that is not there cannot be compared with the one that the programs of the tests load (#7029)
    echo "ERROR: the libqore of the run ($LIBQORE, LIBQORE_BINARY) does not exist; set LIBQORE_BINARY to the build's" \
        "libqore. Exiting." >&2
    exit 1
fi

export QORE_BINARY="$QORE"
export LIBQORE_BINARY="$LIBQORE"

QORE_DIR=`dirname "$QORE"`
# QORE_LIBDIR is where qcc takes libqore from for the programs that it links, and the directory that it records in them
# (before the libqore that it loaded; lib/QoreAOT.cpp getLibqoreDir()), and where the tests look for qcc: one that names
# another directory (an installation) makes the tests' programs load another libqore (#7029)
if [ -n "$QORE_LIBDIR" ] \
        && [ "$(cd "$QORE_LIBDIR" 2>/dev/null && pwd -P)" != "$(cd "$(dirname "$LIBQORE")" && pwd -P)" ]; then
    echo "ERROR: QORE_LIBDIR ($QORE_LIBDIR) is not the directory of the libqore of the run ($LIBQORE): the programs" \
        "that qcc compiles in the tests would load the libqore in QORE_LIBDIR (#7029); unset it or set it to the" \
        "build's directory. Exiting." >&2
    exit 1
fi
if [ -n "$QORE_LIBDIR" ]; then
    # absolute: qcc records the directory in the programs that it links as it is given, and a relative one would be
    # taken from the directory that a program runs in (#7029)
    QORE_LIBDIR=`cd "$QORE_LIBDIR" && pwd -P`
    export QORE_LIBDIR
fi
QORE_BUILD_DIR="$QORE_DIR"
if [ -n "$QORE_LIBDIR" ] && [ -d "$QORE_LIBDIR" ]; then
    QORE_BUILD_DIR="$QORE_LIBDIR"
elif [ -n "$LIBQORE" ]; then
    _libqore_dir=`dirname "$LIBQORE"`
    if [ -d "$_libqore_dir/qlib-qmod" ] || [ -d "$_libqore_dir/modules" ]; then
        QORE_BUILD_DIR="$_libqore_dir"
    elif [ -d "$_libqore_dir/../qlib-qmod" ] || [ -d "$_libqore_dir/../modules" ]; then
        QORE_BUILD_DIR="$_libqore_dir/.."
    fi
fi
QORE_SOURCE_DIR=`pwd -P`
QORE_BUILD_DIR=`cd "$QORE_BUILD_DIR" && pwd -P`
BUILD_MODULE_DIRS=""
BUILD_QMOD_DIR=""
if [ -d "$QORE_BUILD_DIR/modules" ]; then
    for moddir in "$QORE_BUILD_DIR/modules"/*; do
        if [ -d "$moddir" ]; then
            if [ -z "$BUILD_MODULE_DIRS" ]; then
                BUILD_MODULE_DIRS="$moddir"
            else
                BUILD_MODULE_DIRS="$BUILD_MODULE_DIRS:$moddir"
            fi
        fi
    done
fi
if [ -n "$QORE_TEST_QMOD_DIR" ]; then
    if [ ! -d "$QORE_TEST_QMOD_DIR" ]; then
        echo "QORE_TEST_QMOD_DIR does not exist or is not a directory: $QORE_TEST_QMOD_DIR"
        exit 1
    fi
    BUILD_QMOD_DIR="$QORE_TEST_QMOD_DIR"
elif [ "$QORE_TEST_SOURCE_MODULES" != "1" ] && [ -d "$QORE_DIR/qlib-qmod" ]; then
    BUILD_QMOD_DIR="$QORE_DIR/qlib-qmod"
elif [ "$QORE_TEST_SOURCE_MODULES" != "1" ] && [ -d "$QORE_BUILD_DIR/qlib-qmod" ]; then
    BUILD_QMOD_DIR="$QORE_BUILD_DIR/qlib-qmod"
fi
if [ -n "$BUILD_QMOD_DIR" ]; then
    BUILD_QMOD_DIR=`cd "$BUILD_QMOD_DIR" && pwd -P`
fi

# The timeout command (see the time limit of a test below): gtimeout on macOS (GNU coreutils) where there is no timeout
if command -v timeout >/dev/null 2>&1; then
    TIMEOUT_CMD=timeout
elif command -v gtimeout >/dev/null 2>&1; then
    TIMEOUT_CMD=gtimeout
else
    TIMEOUT_CMD=""
fi

# The build must match the tree (qore#6897): the tests and the qlib sources of one tree run with the qore, libqore, qcc
# and .qmod files of another build produced failures that looked like anything but a mismatch.  Before any test runs
# (check_build(), once the library path of the tests is set up, so that each program finds the libqore that it finds
# for the tests), the commit that the build was made from (the "git hash" of qore --version, run through the qore that
# the tests use) is compared with the tree:
# - in a git working tree, the commit must be in the tree's repository, and the files that the build is made from
#   (BUILD_INPUT_PATHSPECS: libqore, the programs, the modules and the CMake files; not the tests, the documentation or
#   the scripts) must not differ between that commit and the working tree.  When the build was configured from this
#   very tree (its CMakeCache.txt names it), a file that differs is accepted if what the tests use that the build makes
#   from it is newer than it (build_references()): the build then has it (an uncommitted change that was built, or a
#   commit made after the build), while a file changed after the build (an edit or a checkout that was not built) is
#   not.  A file that the build makes nothing from that the tests use (a source under examples/ that a test compiles
#   when it runs, a file of a binary module that CMake does not build here, a module in qlib that has no .qmod, which
#   is loaded from its source, a file that is not a source) is not compared, and neither is a file that is gone.  A
#   new file that git does not know of is not seen.  The times tell what a build has only as far as the build writes
#   what the tests use again, so these cases are not seen, and QORE_TEST_ALLOW_BUILD_MISMATCH=1 runs one that is
#   refused wrongly:
#   - a configure that is not followed by a build hides a change of a CMake file (the generator's files are written),
#     and a source of lib/ that a CMake file adds is in no depfile until a build compiles it (see
#     read_libqore_sources());
#   - a CMake file that CMake did not read when it configured the build and that no custom command of the build depends
#     on or runs is not compared (cmake_read_file(), read_cmake_inputs()): a script that a command touching no stamp
#     runs without depending on it (a POST_BUILD command), a record that a tool reads, and a new file that the next
#     configure would read (a Find module, a file that a glob or an EXISTS test finds), which is in no list of what
#     CMake read;
#   - a script of a custom command that touches no stamp is compared with the first output of the command, which keeps
#     its time when the command writes it only if its content changes: a change of the script that leaves the output as
#     it was is refused until the output changes, so such a command of the Qore build touches a stamp (see
#     read_cmake_inputs());
#   - a file removed from libqore, a module in qlib, a binary module or the test programs and not built since;
#   - a header of include/ counts as built when anything that includes such headers was built after it (libqore, qcc,
#     qore, a binary module), so an old libqore is accepted when a module that includes the header was built again;
#     a header that an example module includes too is not compared with the example module;
#   - a source of a test program is compared with each object compiled from it, also that of a helper target that was
#     built once and that a normal build does not make again, which is then refused until that target is built;
#   - an object file that ccache made a hard link or a clone of (hard_link, file_clone) has the time of the cached
#     object, which may be older than a change that was built, so that the change is refused.
# - in a tree without git (an archive), .git-archive-revision must name the commit (an archive that git makes has
#   it, see .gitattributes), and it must be the build's;
# - the qcc that the tests use (tests_qcc(): QCC, QORE_QCC, QORE_QCC_EXECUTABLE, QCC_BIN, the build's qcc, or the one
#   in the PATH) and the .qmod files that they load (the build's qlib-qmod or QORE_TEST_QMOD_DIR,
#   and the build that each qlib/*.qmod symlink points into) must come from the same build: the qore next to each of
#   them must be the qore used or name the same commit.
# A mismatch ends the run with a MISMATCH error naming both commits and the first paths that differ, unless
# QORE_TEST_ALLOW_BUILD_MISMATCH=1, with which the run goes on and says so.  Each program and git command it runs is
# limited to BUILD_CHECK_WAIT seconds by the timeout command (a libqore that hangs in its initialization cannot hold up
# the run), and git never fetches (GIT_NO_LAZY_FETCH: a partial clone would fetch a missing object from the network).
# The files are compared by their size and mtime (core.checkStat=minimal, core.trustctime=false), not by their owner,
# inode and ctime: a CI job runs chown -R on the tree before the tests, which would make git read every file (qore#7615).
# A git command that the time limit killed ends the run with the exit code 75 (EX_TEMPFAIL), and a BUILD CHECK FAILED
# message that says that it is no mismatch (the host is slow or stalled: run the tests again); with
# QORE_TEST_ALLOW_BUILD_MISMATCH=1 the run goes on.

# The files that the build is made from, as git pathspecs from the root of the tree (decided from the inputs of
# CMakeLists.txt): not the tests and the documentation of the binary modules; under examples/, the C and C++ sources and
# CMake files, of which only those that the build compiles count (see build_references())
BUILD_INPUT_PATHSPECS="lib include qlib modules cmake CMakeLists.txt :(glob)*.cpp :(glob)*.c :(glob)*.h :(glob)*.in
:(glob)examples/**/*.cpp :(glob)examples/**/*.cc :(glob)examples/**/*.c :(glob)examples/**/*.h :(glob)examples/**/*.hpp
:(glob)examples/**/*.qpp :(glob)examples/**/CMakeLists.txt :(glob)examples/**/*.cmake :(exclude,glob)modules/*/test/**
:(exclude,glob)modules/*/docs/**"
BUILD_CHECK_WAIT=${QORE_TEST_BUILD_CHECK_WAIT:-60}

# Runs the given command, limited to BUILD_CHECK_WAIT seconds where there is a timeout command
run_build_check() {
    if [ -n "$TIMEOUT_CMD" ]; then
        $TIMEOUT_CMD -s KILL $BUILD_CHECK_WAIT "$@"
    else
        "$@"
    fi
}

# Prints the commit that the given qore was built from (its --version's "git hash", which libqore holds), or nothing
# if it names none.  The qore that the tests use runs with their library path.  Another qore (the second argument is
# 1: the one next to a qcc or to .qmod files) runs with the libqore next to it first in the library path, if it has one,
# as its build's tests would, or else without LD_LIBRARY_PATH, so that it loads the libqore that its own loader finds
# (an installed one): with the tests' path, which comes before its RUNPATH on Linux, it would load the build's libqore
# and name the build's commit.  It runs in a subshell, so that the shell's own LD_LIBRARY_PATH is left as it is.
build_git_hash() {
    (
        if [ "$2" = 1 ]; then
            hash_dir=`dirname "$1"`
            if [ -f "$hash_dir/libqore.so" ] || [ -f "$hash_dir/libqore.dylib" ]; then
                LD_LIBRARY_PATH="$hash_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                export LD_LIBRARY_PATH
            else
                unset LD_LIBRARY_PATH
            fi
        fi
        run_build_check "$1" --version 2>/dev/null
    ) | sed -n 's/^[	 ]*git hash:[	 ]*\([0-9a-f]\{40,64\}\)[	 ]*$/\1/p' | head -1
}

# Runs git in the tree; safe.directory: a tree that another user owns (a CI job's checkout) is read all the same.
# The commands read the build's commit and its files only, which a shallow clone of that commit has (see
# examples/test/runner/test_ci_shallow_clone.py).
tree_git() {
    # env: "VAR=value function" would leave the variable set (and exported) in bash
    run_build_check env GIT_NO_LAZY_FETCH=1 git -c safe.directory='*' -C "$QORE_SOURCE_DIR" "$@"
}

# Prints the physical path of the given directory, or nothing
physical_dir() {
    (cd "$1" 2>/dev/null && pwd -P)
}

# Prints the physical path of the given file (its directories and its own symbolic links resolved), or nothing
physical_file() {
    (
        file_name=$1
        while :; do
            cd "`dirname "$file_name"`" 2>/dev/null || exit 1
            file_name=`basename "$file_name"`
            if [ ! -L "$file_name" ]; then
                break
            fi
            file_name=`readlink "$file_name"`
        done
        echo "`pwd -P`/$file_name"
    )
}

# Match TestInterpreter::qcc_compiler() so the runner checks the compiler the tests will use.
tests_qcc() {
    for qcc_candidate in "$QCC" "$QORE_QCC" "$QORE_QCC_EXECUTABLE" "$QCC_BIN"; do
        if [ -n "$qcc_candidate" ]; then
            case "$qcc_candidate" in
                */*) echo "$qcc_candidate" ;;
                *) command -v "$qcc_candidate" 2>/dev/null ;;
            esac
            return
        fi
    done
    if [ -f "$QORE_DIR/qcc" ] && [ -x "$QORE_DIR/qcc" ]; then
        echo "$QORE_DIR/qcc"
    elif [ ! -f "$QORE_DIR/CMakeCache.txt" ]; then
        command -v qcc 2>/dev/null
    fi
}

# Returns 0 if the given file is a Mach-O program (thin or universal)
is_macho() {
    case "`od -An -tx1 -N4 "$1" 2>/dev/null | tr -d ' \n'`" in
        cffaedfe|cefaedfe|feedfacf|feedface|cafebabe|bebafeca) return 0 ;;
    esac
    return 1
}

# Prints the paths, symbolic links resolved, of the libqore images that the loader reports for the given program
# (macOS), run with --version within BUILD_CHECK_WAIT seconds.  env sets DYLD_PRINT_LIBRARIES for the program itself,
# after the timeout command, which macOS may protect (/usr/bin/timeout), so that it is not removed
loaded_libqore() {
    run_build_check env DYLD_PRINT_LIBRARIES=1 "$1" --version 2>&1 >/dev/null </dev/null \
        | sed -n 's/^dyld[^ ]* \(<[^>]*> \)\{0,1\}\(\/.*\/libqore\.[^/]*dylib\)$/\2/p' \
        | while IFS= read -r loaded_lib; do
            physical_file "$loaded_lib" || echo "$loaded_lib"
        done
}

# Ends the run unless the given program (a description, then the program) is a Mach-O program that loads the build's
# libqore (EXPECTED_LIBQORE) and no other (#7029)
check_loaded_libqore() {
    if [ ! -f "$2" ] || ! is_macho "$2"; then
        echo "ERROR: $1 is not a Mach-O program: the libqore that it loads cannot be checked; the tests could run on" \
            "another libqore (#7029). Exiting." >&2
        exit 1
    fi
    check_loaded=`loaded_libqore "$2"`
    if [ -z "$check_loaded" ]; then
        echo "ERROR: $1 reports no libqore (DYLD_PRINT_LIBRARIES): the libqore that it loads cannot be checked; the" \
            "tests could run on another libqore (#7029). Exiting." >&2
        exit 1
    fi
    while IFS= read -r check_lib; do
        if [ "$check_lib" != "$EXPECTED_LIBQORE" ]; then
            echo "ERROR: $1 loads $check_lib, not the libqore of the run ($LIBQORE, $EXPECTED_LIBQORE); the tests" \
                "would run on another libqore (#7029).$3 Exiting." >&2
            exit 1
        fi
    done <<CHECK_LOADED_EOF
$check_loaded
CHECK_LOADED_EOF
}

BUILD_MISMATCH=""
# Adds a line to the description of the mismatch
build_mismatch() {
    BUILD_MISMATCH="$BUILD_MISMATCH  $*
"
}

# Why the tree could not be compared with the build in time, or nothing: not a mismatch (qore#7615)
BUILD_CHECK_ERROR=""
# Returns 0 if the exit code is that of a command that the time limit of run_build_check() ended: 124, or 137 where
# the timeout command passes on the kill (BusyBox)
build_check_killed() {
    [ "$1" -eq 124 ] || [ "$1" -eq 137 ]
}

# Checks that the qore next to the given file (qcc, or a .qmod directory: the first argument names it) is the build's,
# or names the build's commit
check_companion_build() {
    companion_dir=`physical_dir "$2"`
    if [ -n "$companion_dir" ] && [ "$companion_dir" = "$QORE_BUILD_DIR" ]; then
        return
    fi
    if [ -n "$companion_dir" ] && [ -x "$companion_dir/qore" ]; then
        companion_hash=`build_git_hash "$companion_dir/qore" 1`
        if [ "$companion_hash" = "$BUILD_HASH" ]; then
            return
        fi
        build_mismatch "$1: from the build in $companion_dir, made from commit ${companion_hash:-unknown}, not" \
            "$BUILD_HASH"
        return
    fi
    build_mismatch "$1: from $2, which has no qore that names its commit: they cannot be told to be the build's"
}

# Adds each of the given files that exists to BUILD_REFS, one per line (a pattern of the shell that matches nothing
# stays as it is, and does not exist)
add_build_refs() {
    for build_ref in "$@"; do
        if [ -e "$build_ref" ]; then
            case "
$BUILD_REFS" in
                *"
$build_ref
"*) ;;
                *) BUILD_REFS="$BUILD_REFS$build_ref
" ;;
            esac
        fi
    done
}

# Adds to BUILD_REFS the object files that the build compiled from the given source file under examples/ (CMake writes
# them in the build directory of the source's CMake directory, as <that directory>/CMakeFiles/<target>.dir/<source>.o,
# so each directory that contains the source is tried), or, with a second argument, those compiled from the sources of
# the given directory itself (not of its subdirectories)
add_build_objects() {
    object_prefix=""
    object_rest=$1
    while :; do
        object_dir=$QORE_BUILD_DIR/${object_prefix:+$object_prefix/}CMakeFiles
        if [ -z "$2" ]; then
            add_build_refs "$object_dir/"*.dir/"$object_rest.o"
        elif [ -n "$object_rest" ]; then
            add_build_refs "$object_dir/"*.dir/"$object_rest"/*.o
        else
            add_build_refs "$object_dir/"*.dir/*.o
            return
        fi
        case "$object_rest" in
            */*)
                object_prefix=${object_prefix:+$object_prefix/}${object_rest%%/*}
                object_rest=${object_rest#*/}
                ;;
            *)
                if [ -z "$2" ]; then
                    return
                fi
                object_prefix=${object_prefix:+$object_prefix/}$object_rest
                object_rest=""
                ;;
        esac
    done
}

# Adds to BUILD_REFS the object files of the targets of the given directory under examples/ (an example module, built
# by add_subdirectory()): those in its build directory, in its target directories up to two levels deep
add_module_objects() {
    object_dir=$QORE_BUILD_DIR/$1/CMakeFiles
    add_build_refs "$object_dir/"*.dir/*.o "$object_dir/"*.dir/*/*.o "$object_dir/"*.dir/*/*/*.o
}

# Prints the directory of the example module of the given file under examples/: the nearest directory, from the file's
# own up to examples/, whose CMakeLists.txt defines a target; nothing if there is none
example_module_dir() {
    module_dir=${1%/*}
    while [ "$module_dir" != examples ] && [ -n "$module_dir" ]; do
        if [ -f "$QORE_SOURCE_DIR/$module_dir/CMakeLists.txt" ] \
                && grep -Eq '^[	 ]*(add_library|add_executable|qore_binary_module|qore_external_binary_module)[	 ]*\(' \
                "$QORE_SOURCE_DIR/$module_dir/CMakeLists.txt" 2>/dev/null; then
            echo "$module_dir"
            return
        fi
        case "$module_dir" in
            */*) module_dir=${module_dir%/*} ;;
            *) return ;;
        esac
    done
}

# Prints the .qmod that the tests load for the given module in qlib, in either layout (qlib/<name>.qmod for a module
# in one file, qlib/<name>/<name>.qmod for a separated one; see cmake/QoreMacros.cmake): the build's, or the one that
# qlib links to; nothing if there is none (the module is loaded from its source)
qlib_module_qmod() {
    for qmod in "$BUILD_QMOD_DIR/$1.qmod" "$BUILD_QMOD_DIR/$1/$1.qmod" "$QORE_SOURCE_DIR/qlib/$1.qmod" \
            "$QORE_SOURCE_DIR/qlib/$1/$1.qmod"; do
        case "$qmod" in
            /*) ;;
            *) continue ;;
        esac
        if [ -e "$qmod" ]; then
            echo "$qmod"
            return
        fi
    done
}

# Sets LIBQORE_SOURCES to the C and C++ sources of lib/ (relative to the tree, one per line, between newlines) that
# the compiler read for libqore, from the depfiles that it wrote next to libqore's objects (<build>/CMakeFiles/
# libqore.dir/**/*.o.d), and LIBQORE_DEPFILES to 1; a source can be in libqore without an object of its own: the single
# compilation unit, which is the default, includes most of them, and in a build with an object for each source, a few
# are included by another one (the handlers of the expression registries).  Only CMake's Makefile generators leave the
# depfiles there (CMakeCache.txt's CMAKE_GENERATOR): Ninja keeps the dependencies in .ninja_deps and removes the
# depfiles of what it compiles, so that those left are a former Makefile build's.  Where there are none, where they
# name no source of lib/, or where they cannot be read within the time limit, LIBQORE_DEPFILES is 0, and every source
# is compared.  A depfile's paths escape a space ("\ "), "#" ("\#") and "$" ("$$"), and continue on the next line after
# a "\"; "x/../" and "./" are removed from a path.  They start with the source directory that CMake was configured
# with (build_source) or with the tree's physical path.  The file names are listed and the files read by one command
# each, each limited in time, so that nothing is left running when a file system stalls.
read_libqore_sources() {
    LIBQORE_SOURCES_READ=1
    LIBQORE_DEPFILES=0
    LIBQORE_SOURCES=""
    if ! run_build_check grep -q '^CMAKE_GENERATOR:INTERNAL=.*Makefiles[[:space:]]*$' "$QORE_BUILD_DIR/CMakeCache.txt" \
            2>/dev/null; then
        return
    fi
    depfile_list=`mktemp "${TMPDIR:-/tmp}/qore-build-depfiles.XXXXXX"` || return
    BUILD_CHECK_FILES="$BUILD_CHECK_FILES $depfile_list"
    if ! run_build_check find "$QORE_BUILD_DIR/CMakeFiles/libqore.dir" -name '*.o.d' > "$depfile_list" 2>/dev/null \
            || [ ! -s "$depfile_list" ]; then
        rm -f "$depfile_list"
        return
    fi
    # $(...): backslashes in the program are not taken by the shell, as in `...`
    libqore_sources=$(run_build_check env QORE_DEP_PREFIX_A="${build_source%/}/" QORE_DEP_PREFIX_B="$QORE_SOURCE_DIR/" \
        awk 'function add(t,   a, b) {
            # only a C or C++ source (most are headers)
            if (t !~ /\.(c|cc|cpp)$/) {
                return
            }
            # "x/../" and "./" are removed
            while (sub(/\/\.\//, "/", t)) {
            }
            while (sub(/\/[^\/]+\/\.\.\//, "/", t)) {
            }
            a = ENVIRON["QORE_DEP_PREFIX_A"]
            b = ENVIRON["QORE_DEP_PREFIX_B"]
            if (a != "/" && index(t, a) == 1) {
                t = substr(t, length(a) + 1)
            } else if (index(t, b) == 1) {
                t = substr(t, length(b) + 1)
            } else {
                return
            }
            if (t ~ /^lib\/.*\.(c|cc|cpp)$/ && !(t in seen)) {
                seen[t] = 1
                print t
            }
        }
        BEGIN {
            # a read that fails (a depfile that cannot be read, or that is removed while it is read) ends the read with
            # an error, so that every source is compared
            while ((list_rc = (getline file < ARGV[1])) > 0) {
                # a line ends a token: one that continues ends with a "\" after a space
                while ((line_rc = (getline line < file)) > 0) {
                    if (substr(line, length(line), 1) == "\\") {
                        line = substr(line, 1, length(line) - 1)
                    }
                    if (index(line, "\\") == 0 && index(line, "$$") == 0) {
                        n = split(line, tokens, /[ \t]+/)
                        for (i = 1; i <= n; ++i) {
                            if (tokens[i] != "") {
                                add(tokens[i])
                            }
                        }
                        continue
                    }
                    token = ""
                    n = length(line)
                    for (i = 1; i <= n; ++i) {
                        c = substr(line, i, 1)
                        d = substr(line, i + 1, 1)
                        if (c == "\\" && (d == " " || d == "#" || d == "\\")) {
                            token = token d
                            ++i
                        } else if (c == "$" && d == "$") {
                            token = token "$"
                            ++i
                        } else if (c == " " || c == "\t") {
                            if (token != "") {
                                add(token)
                            }
                            token = ""
                        } else {
                            token = token c
                        }
                    }
                    if (token != "") {
                        add(token)
                    }
                }
                if (line_rc < 0) {
                    exit 1
                }
                close(file)
            }
            if (list_rc < 0) {
                exit 1
            }
            exit
        }' "$depfile_list" 2>/dev/null)
    depfile_rc=$?
    rm -f "$depfile_list"
    if [ $depfile_rc -ne 0 ] || [ -z "$libqore_sources" ]; then
        return
    fi
    LIBQORE_SOURCES="
$libqore_sources
"
    LIBQORE_DEPFILES=1
}

# Sets CMAKE_INPUTS to the files of the tree that CMake read when it configured the build (relative to the tree, one per
# line, between newlines), as the generator records them to run CMake again when one of them changes: the
# CMAKE_MAKEFILE_DEPENDS list of <build>/CMakeFiles/Makefile.cmake (the Makefile generators) or the inputs of the
# RERUN_CMAKE statement of the Ninja files (see below), and CMAKE_INPUTS_KNOWN to 1; where neither can be read within
# the time limit, or the list does not name the tree's CMakeLists.txt, CMAKE_INPUTS_KNOWN is 0, and every CMake file is
# compared (issue #7900).  It sets CMAKE_CONFIGURE_STAMP to the file that the generator writes whenever CMake
# configures the build, which a file that CMake read is compared with: CMakeFiles/Makefile.cmake, build.ninja
# (CMakeFiles/common.ninja with Ninja Multi-Config), or else CMakeCache.txt; CMake writes CMakeCache.txt only when the
# cache changes, so that a configure after a change of a CMake file leaves it older than the change (issue #7902).
# In the same read, it sets CMAKE_COMMAND_DEPS to the files of the CMake kinds of the tree (those of the case in
# build_references()) that a custom command of the build depends on or runs, each with a file that the command writes
# whenever it runs, as "<file><TAB><written file>" lines, the written file an absolute path (issue #7902):
# - a command that touches files (cmake -E touch <file>..., its stamps): each file that it depends on (a script, a
#   helper script, a template) and each script that it runs (cmake -P <script>) is paired with each stamp; a command of
#   a target that runs its commands at each build touches a stamp so (cmake/QoreMacrosIntern.cmake), and so does a
#   command that writes its real output only when its content changes (cmake/QoreStampedCommand.cmake), which keeps its
#   time then and would be refused for good;
# - another command: each file that it depends on is paired with its first output (a stamp that a script touches, such
#   as the SUCCESS_STAMP of cmake/QoreWriteContentDigest.cmake, or a file that it writes at each run); a script that it
#   runs without depending on it (a POST_BUILD command of a target) is in no pair.
# The Makefile generators write a command as a rule of <build>/<directory>/CMakeFiles/<target>.dir/build.make, for
# each target of the CMAKE_DEPEND_INFO_FILES list of Makefile.cmake (not the projects that FetchContent builds while
# CMake configures, under _deps/*-subbuild): "<first output>: <file>" lines (make escapes "\", " ", "#" with "\", "$"
# as "$$" and "=" as "$(EQUALS)"), and the command lines after them, each starting with a tab ("$$" is "$").  Ninja
# writes it as a CUSTOM_COMMAND statement: "build <outputs> | <implicit outputs>: CUSTOM_COMMAND <inputs> | <implicit
# inputs> || <order-only inputs>", whose outputs are its OUTPUT and then its BYPRODUCTS, with the command lines in its
# COMMAND variable (on an indented line after it), joined with "&&" (Ninja escapes " ", ":" and "$" with "$").  The
# command lines are split into words as the shell splits them (quotes and backslashes), and a "cd <directory>" sets the
# directory of the relative paths after it.  The Ninja files are <build>/build.ninja, or, with the Ninja Multi-Config
# generator, <build>/CMakeFiles/common.ninja and the CMakeFiles/impl-<configuration>.ninja of the configuration of the
# qore under test (the directory under the build directory that it is in, if there is such a file for it, or else the
# default configuration, which build.ninja includes).
# A path that is not absolute is relative to the build directory; "x/../" and "./" are removed, and the source directory
# that CMake was configured with (build_source) or the tree's physical path is removed from the start of a file of the
# tree.  Ninja continues a statement on the next line (without its leading blanks) after a "$" at the end of a line.
CMAKE_INPUTS_READ=0
read_cmake_inputs() {
    CMAKE_INPUTS_READ=1
    CMAKE_INPUTS_KNOWN=0
    CMAKE_INPUTS=""
    CMAKE_COMMAND_DEPS=""
    CMAKE_CONFIGURE_STAMP=$QORE_BUILD_DIR/CMakeCache.txt
    if [ -f "$QORE_BUILD_DIR/CMakeFiles/Makefile.cmake" ]; then
        set -- "$QORE_BUILD_DIR/CMakeFiles/Makefile.cmake"
        cmake_inputs_kind=make
    elif [ -f "$QORE_BUILD_DIR/build.ninja" ]; then
        cmake_inputs_kind=ninja
        # Ninja Multi-Config: build.ninja includes the files of the default configuration
        cmake_inputs_config=`sed -n 's|^include CMakeFiles/impl-\(.*\)\.ninja$|\1|p' "$QORE_BUILD_DIR/build.ninja" \
            2>/dev/null | head -1`
        if [ -n "$cmake_inputs_config" ] && [ -f "$QORE_BUILD_DIR/CMakeFiles/common.ninja" ]; then
            cmake_inputs_qore_dir=`physical_dir "$QORE_DIR"`
            case "$cmake_inputs_qore_dir" in
                "${QORE_BUILD_DIR%/}"/*)
                    cmake_inputs_qore_config=${cmake_inputs_qore_dir#"${QORE_BUILD_DIR%/}"/}
                    cmake_inputs_qore_config=${cmake_inputs_qore_config%%/*}
                    if [ -f "$QORE_BUILD_DIR/CMakeFiles/impl-$cmake_inputs_qore_config.ninja" ]; then
                        cmake_inputs_config=$cmake_inputs_qore_config
                    fi
                    ;;
            esac
            set -- "$QORE_BUILD_DIR/CMakeFiles/common.ninja" \
                "$QORE_BUILD_DIR/CMakeFiles/impl-$cmake_inputs_config.ninja"
        else
            set -- "$QORE_BUILD_DIR/build.ninja"
        fi
    else
        return
    fi
    # the first file is the one that the generator writes whenever CMake configures the build (see above)
    CMAKE_CONFIGURE_STAMP=$1
    # $(...): backslashes in the program are not taken by the shell, as in `...`.  The program prints "I<TAB><file>"
    # for a file that CMake read, "C<TAB><file><TAB><written file>" for a pair of CMAKE_COMMAND_DEPS, and "K" at the
    # end if the list of the files that CMake read names the tree CMakeLists.txt.
    cmake_inputs=$(run_build_check env QORE_DEP_PREFIX_A="${build_source%/}/" QORE_DEP_PREFIX_B="$QORE_SOURCE_DIR/" \
        QORE_DEP_BUILD="${QORE_BUILD_DIR%/}/" QORE_DEP_KIND="$cmake_inputs_kind" awk '
        # removes the escapes of Ninja: "$" and the character after it are that character
        function unescape(s,   r, i, n, c) {
            if (!index(s, "$")) {
                return s
            }
            r = ""
            n = length(s)
            for (i = 1; i <= n; ++i) {
                c = substr(s, i, 1)
                if (c == "$" && i < n) {
                    c = substr(s, ++i, 1)
                }
                r = r c
            }
            return r
        }
        # removes the escapes of the Makefile generators: "\" and the character after it are that character, "$$" is "$"
        # and "$(EQUALS)" is "="
        function make_unescape(s,   r, i, n, c) {
            if (!index(s, "\\") && !index(s, "$")) {
                return s
            }
            r = ""
            n = length(s)
            for (i = 1; i <= n; ++i) {
                c = substr(s, i, 1)
                if (c == "\\" && i < n) {
                    c = substr(s, ++i, 1)
                } else if (c == "$" && substr(s, i + 1, 1) == "$") {
                    ++i
                } else if (c == "$" && substr(s, i + 1, 8) == "(EQUALS)") {
                    c = "="
                    i += 8
                }
                r = r c
            }
            return r
        }
        # splits the given text at its spaces into words[1..n] and returns n: a part that ends in an odd number of the
        # escape character ("$" for Ninja, "\" for make) is joined with the next one (the space is escaped), and empty
        # words are left out; the words keep their escapes.  The text is split, not read character by character (a line
        # of thousands of paths would take seconds so with some awks).
        function split_words(s, words, e,   parts, n, j, k, m, t, esc, part) {
            n = split(s, parts, / /)
            m = 0
            t = ""
            esc = 0
            for (j = 1; j <= n; ++j) {
                part = parts[j]
                if (esc) {
                    t = t " " part
                } else {
                    if (t != "") {
                        words[++m] = t
                    }
                    t = part
                }
                k = length(part)
                while (k > 0 && substr(part, k, 1) == e) {
                    --k
                }
                esc = (length(part) - k) % 2
            }
            if (t != "") {
                words[++m] = t
            }
            return m
        }
        # splits a command line into words[1..n] as the shell does and returns n: blanks separate words outside quotes,
        # a backslash outside quotes takes the next character, nothing is special between single quotes, and between
        # double quotes a backslash takes a "$", a backquote, a double quote or a backslash after it
        function shell_words(s, words,   n, i, c, d, t, q, inword) {
            n = 0
            t = ""
            q = ""
            inword = 0
            for (i = 1; i <= length(s); ++i) {
                c = substr(s, i, 1)
                if (q == "\047") {
                    if (c == "\047") {
                        q = ""
                    } else {
                        t = t c
                    }
                } else if (q == "\"") {
                    if (c == "\"") {
                        q = ""
                    } else if (c == "\\" && index("$`\"\\", d = substr(s, i + 1, 1)) && d != "") {
                        t = t d
                        ++i
                    } else {
                        t = t c
                    }
                } else if (c == " " || c == "\t") {
                    if (inword) {
                        words[++n] = t
                        t = ""
                        inword = 0
                    }
                } else {
                    inword = 1
                    if (c == "\047" || c == "\"") {
                        q = c
                    } else if (c == "\\" && i < length(s)) {
                        t = t substr(s, ++i, 1)
                    } else {
                        t = t c
                    }
                }
            }
            if (inword) {
                words[++n] = t
            }
            return n
        }
        # the given path made absolute (relative to the build directory), with "x/../" and "./" removed
        function absolute(t) {
            if (substr(t, 1, 1) != "/") {
                t = ENVIRON["QORE_DEP_BUILD"] t
            }
            while (sub(/\/\.\//, "/", t)) {
            }
            while (sub(/\/[^\/]+\/\.\.\//, "/", t)) {
            }
            return t
        }
        # the given path relative to the tree, or "" if it is not in the tree
        function tree_path(t,   a, b) {
            if (t == "") {
                return ""
            }
            t = absolute(t)
            a = ENVIRON["QORE_DEP_PREFIX_A"]
            b = ENVIRON["QORE_DEP_PREFIX_B"]
            if (a != "/" && index(t, a) == 1) {
                return substr(t, length(a) + 1)
            }
            if (index(t, b) == 1) {
                return substr(t, length(b) + 1)
            }
            return ""
        }
        # the given file of the tree if it is of the CMake kinds, else ""
        function cmake_kind(t) {
            t = tree_path(t)
            if (t == "" || index(t, "\t") || !(t ~ /(^|\/)CMakeLists\.txt$/ || t ~ /\.cmake$/ || t ~ /^cmake\// \
                    || t ~ /\.in$/)) {
                return ""
            }
            return t
        }
        # a file that CMake read
        function add(t) {
            t = tree_path(t)
            if (t == "") {
                return
            }
            if (t == "CMakeLists.txt") {
                top = 1
            }
            print "I\t" t
        }
        # a file that the command being read depends on
        function add_command_input(t) {
            t = cmake_kind(t)
            if (t != "") {
                deps[++ndeps] = t
            }
        }
        # a command line of the command being read (without the escapes of the generator), kept until the end of the
        # command if it may run a script or touch a file
        function add_command_line(s) {
            if (index(s, "-E touch ")) {
                touches = 1
            } else if (!index(s, "-P ")) {
                return
            }
            lines[++nlines] = s
        }
        # a command line of a command that touches a file: the scripts that it runs (cmake -P <script>) and the files
        # that it touches (cmake -E touch <file>...)
        function command_line(s,   words, n, i, dir, p, t) {
            n = shell_words(s, words)
            dir = ""
            for (i = 1; i <= n; ++i) {
                if (words[i] == "cd" && i < n) {
                    p = words[++i]
                    dir = (substr(p, 1, 1) == "/" || dir == "") ? p : dir "/" p
                } else if (words[i] == "-P" && i < n) {
                    p = words[++i]
                    t = cmake_kind((substr(p, 1, 1) == "/" || dir == "") ? p : dir "/" p)
                    if (t != "") {
                        scripts[++nscripts] = t
                    }
                } else if (words[i] == "-E" && i < n && words[i + 1] == "touch") {
                    for (i += 2; i <= n && words[i] !~ /^(&&|\|\||;|\|)$/; ++i) {
                        p = words[i]
                        stamps[++nstamps] = absolute((substr(p, 1, 1) == "/" || dir == "") ? p : dir "/" p)
                    }
                }
            }
        }
        # the end of a command: prints its pairs (see above); first_output is its first output, as the generator writes
        # it (unescaped by first_kind: "make" or "ninja")
        function end_command(   j, k, out, words) {
            # the command lines are read only if one of them touches a file (most of those that run a script are the
            # clean rules of the targets)
            if (touches) {
                for (j = 1; j <= nlines; ++j) {
                    command_line(lines[j])
                }
            }
            nlines = 0
            touches = 0
            if (nstamps) {
                for (k = 1; k <= nstamps; ++k) {
                    for (j = 1; j <= ndeps; ++j) {
                        print "C\t" deps[j] "\t" stamps[k]
                    }
                    for (j = 1; j <= nscripts; ++j) {
                        print "C\t" scripts[j] "\t" stamps[k]
                    }
                }
            } else if (ndeps && first_output != "") {
                # the targets of a rule of make (one, as CMake writes them)
                if (first_kind == "make" && split_words(first_output, words, "\\")) {
                    first_output = words[1]
                }
                out = absolute(first_kind == "make" ? make_unescape(first_output) : unescape(first_output))
                for (j = 1; j <= ndeps; ++j) {
                    print "C\t" deps[j] "\t" out
                }
            }
            ndeps = 0
            nscripts = 0
            nstamps = 0
            first_output = ""
        }
        # a statement of Ninja (without "build "): the outputs end at the word that ends in a ":" that is not escaped
        # (an even number of "$" before it), then come the rule and the inputs.  Returns the rule; the inputs of a
        # RERUN_CMAKE statement are the files that CMake read, those of a CUSTOM_COMMAND statement start a command.
        function ninja_statement(s,   words, n, j, k, m, t, phase, sep, rule) {
            n = split_words(s, words, "$")
            phase = 0
            for (j = 1; j <= n; ++j) {
                t = words[j]
                if (phase == 0) {
                    sep = 0
                    k = length(t)
                    if (substr(t, k, 1) == ":") {
                        m = k - 1
                        while (m > 0 && substr(t, m, 1) == "$") {
                            --m
                        }
                        if ((k - 1 - m) % 2 == 0) {
                            sep = 1
                            t = substr(t, 1, k - 1)
                        }
                    }
                    if (t != "" && first == "") {
                        first = t
                    }
                    if (sep) {
                        phase = 1
                    }
                } else if (phase == 1) {
                    rule = t
                    if (rule != "CUSTOM_COMMAND" && rule != "RERUN_CMAKE") {
                        return rule
                    }
                    if (rule == "CUSTOM_COMMAND") {
                        end_command()
                        first_output = first
                        first_kind = "ninja"
                    }
                    phase = 2
                } else if (t == "||" || t == "|@") {
                    break
                } else if (t != "|") {
                    if (rule == "RERUN_CMAKE") {
                        add(unescape(t))
                    } else {
                        add_command_input(unescape(t))
                    }
                }
            }
            return rule
        }
        # the build.make next to the given DependInfo.cmake (of CMAKE_DEPEND_INFO_FILES): a command is the rules of a
        # target (one or more lines "<target>: <dependency>") and the command lines after them
        function build_make(f,   l, c, i, target, deps_text, targets, n, j, recipe, line) {
            sub(/DependInfo\.cmake$/, "build.make", f)
            if (substr(f, 1, 1) != "/") {
                f = ENVIRON["QORE_DEP_BUILD"] f
            }
            target = ""
            recipe = 0
            while ((getline l < f) > 0) {
                c = substr(l, 1, 1)
                if (c == "\t") {
                    # a command line of the current target
                    if (target != "" && (index(l, "-P ") || index(l, "-E touch "))) {
                        line = substr(l, 2)
                        gsub(/\$\$/, "$", line)
                        add_command_line(line)
                    }
                    recipe = 1
                    continue
                }
                # the ":" of a rule: the first one that a blank or the end of the line follows and that is not escaped
                i = (c == "#" || c == "") ? 0 : ((match(l, /[^\\]:[ \t]/) || match(l, /[^\\]:$/)) ? RSTART + 1 : 0)
                if (!i) {
                    end_command()
                    target = ""
                    continue
                }
                # a rule: another target, or one after the command lines of the same one, starts another command
                if (recipe || substr(l, 1, i - 1) != target) {
                    end_command()
                    target = substr(l, 1, i - 1)
                    recipe = 0
                    first_output = target
                    first_kind = "make"
                }
                # only a line that names a file of the CMake kinds is read (most rules are those of the objects)
                deps_text = substr(l, i + 1)
                if (index(deps_text, ".cmake") || index(deps_text, "cmake/") || index(deps_text, "CMakeLists.txt") \
                        || index(deps_text, ".in")) {
                    gsub(/\t/, " ", deps_text)
                    n = split_words(deps_text, targets, "\\")
                    for (j = 1; j <= n; ++j) {
                        add_command_input(make_unescape(targets[j]))
                    }
                }
            }
            end_command()
            close(f)
        }
        BEGIN {
            kind = ENVIRON["QORE_DEP_KIND"]
        }
        # Makefile.cmake: one quoted path per line in the lists of set(CMAKE_MAKEFILE_DEPENDS ...) and
        # set(CMAKE_DEPEND_INFO_FILES ...)
        kind == "make" && /^set\(CMAKE_MAKEFILE_DEPENDS/ {
            in_list = 1
            next
        }
        kind == "make" && /^set\(CMAKE_DEPEND_INFO_FILES/ {
            in_info = 1
            next
        }
        kind == "make" && (in_list || in_info) {
            if ($0 ~ /^[ \t]*\)/) {
                if (in_list) {
                    found = 1
                }
                in_list = 0
                in_info = 0
                next
            }
            line = $0
            sub(/^[ \t]*"/, "", line)
            sub(/"[ \t]*$/, "", line)
            if (in_list) {
                add(line)
            } else {
                build_make(line)
            }
            next
        }
        # the Ninja files: the statements, continued after a "$" at the end of a line, and the COMMAND variable of a
        # CUSTOM_COMMAND statement on an indented line after it; any other line ends a command
        kind == "ninja" {
            if (in_stmt) {
                line = $0
                sub(/^[ \t]+/, "", line)
            } else if (substr($0, 1, 6) == "build ") {
                line = $0
            } else {
                if (in_command && $0 ~ /^[ \t]+COMMAND = /) {
                    line = $0
                    sub(/^[ \t]+COMMAND = /, "", line)
                    add_command_line(unescape(line))
                } else if ($0 !~ /^[ \t]/) {
                    end_command()
                    in_command = 0
                }
                next
            }
            # an odd number of "$" at the end: the last one continues the statement
            k = length(line)
            while (k > 0 && substr(line, k, 1) == "$") {
                --k
            }
            more = (length(line) - k) % 2
            if (more) {
                line = substr(line, 1, length(line) - 1)
            }
            stmt = stmt line
            in_stmt = 1
            if (more) {
                next
            }
            in_stmt = 0
            s = stmt
            stmt = ""
            first = ""
            end_command()
            rule = ninja_statement(substr(s, 7))
            in_command = (rule == "CUSTOM_COMMAND")
            if (rule == "RERUN_CMAKE") {
                found = 1
            }
            next
        }
        END {
            end_command()
            if (found && top) {
                print "K"
            }
        }' "$@") || return
    CMAKE_COMMAND_DEPS=`printf '%s\n' "$cmake_inputs" | sed -n 's/^C	//p'`
    case "$cmake_inputs" in
        K|*"
K") ;;
        *) return ;;
    esac
    CMAKE_INPUTS="
`printf '%s\n' "$cmake_inputs" | sed -n 's/^I	//p'`
"
    CMAKE_INPUTS_KNOWN=1
}

# Returns 0 if CMake read the given file of the tree when it configured the build, or if that cannot be known (see
# read_cmake_inputs())
cmake_read_file() {
    if [ $CMAKE_INPUTS_READ -eq 0 ]; then
        read_cmake_inputs
    fi
    if [ $CMAKE_INPUTS_KNOWN -eq 0 ]; then
        return 0
    fi
    case "$CMAKE_INPUTS" in
        *"
$1
"*) return 0 ;;
    esac
    return 1
}

# Adds to BUILD_REFS the files that the custom commands of the build that depend on the given file of the tree or run it
# write whenever they run (see read_cmake_inputs())
add_command_outputs() {
    if [ $CMAKE_INPUTS_READ -eq 0 ]; then
        read_cmake_inputs
    fi
    case "
$CMAKE_COMMAND_DEPS" in
        *"
$1	"*) ;;
        *) return ;;
    esac
    while IFS='	' read -r command_input command_output; do
        if [ "$command_input" = "$1" ]; then
            add_build_refs "$command_output"
        fi
    done <<COMMAND_DEPS_EOF
$CMAKE_COMMAND_DEPS
COMMAND_DEPS_EOF
}

# Sets BUILD_REFS to the files that the tests use that the build makes from the given changed file (relative to the
# tree), one per line, whose times tell whether the build has the change (see above), or to nothing if the tests use
# nothing that the build makes from it.  BUILD_REFS_ANY is 1 if the build has the change when the file is older than
# any of them, and 0 if it must be older than all.  Each is found with the shell's own commands, so that a diff of many
# files costs little.  Only a file of a kind that a target compiles is compared, and only with what the tests use,
# never with an object of a helper target that a normal build does not make again (such as one that compiles libqore's
# sources once more), which would keep a file refused for good:
# - a CMake file: the file that the generator writes when CMake configures the build again (CMAKE_CONFIGURE_STAMP, see
#   read_cmake_inputs()), if CMake read the file when it configured the build (cmake_read_file()), and the files that
#   the custom commands that depend on it or run it write whenever they run (their stamps, or else their first outputs;
#   see read_cmake_inputs()); under examples/, only that file, and only for one in a directory that CMake has
#   processed;
# - a source of a module in qlib (.qm, .qc; not its other files, which the .qmod does not hold): the module's .qmod
#   (see qlib_module_qmod()), or nothing (it is loaded from its source);
# - a source of libqore (lib/: C, C++, qpp, bison, flex, assembler and headers): libqore, but nothing for a C or C++
#   source that the compiler did not read for libqore in a build of this tree (a file of another platform, or a
#   program's own; see read_libqore_sources());
# - a header of include/: any of libqore, qcc, qore and the binary modules' files (BUILD_REFS_ANY): a header that only
#   modules include is in a module that was built again, not in libqore;
# - a source of a binary module (modules/<name>/: C, C++, qpp, headers, Qore): the module's file, or nothing if the
#   build has not built it;
# - a C or C++ source at the root of the tree: the program it is part of (qcc, qr, qore);
# - a file under examples/: the objects compiled from it (a test program's source: a helper target's object, if one was
#   built once, is compared too), or, for a header or a qpp file, the objects compiled from the sources of its own
#   directory and those of its example module's targets (see example_module_dir()), never of a directory above; or
#   nothing (a source that a test compiles when it runs, which CMake does not compile).
build_references() {
    BUILD_REFS=""
    BUILD_REFS_ANY=0
    case "$1" in
        examples/*/CMakeLists.txt|examples/*.cmake)
            # only one that CMake has processed (a build directory of its own): a test compiles some fixtures with a
            # CMakeLists.txt of their own when it runs
            if [ -d "$QORE_BUILD_DIR/${1%/*}/CMakeFiles" ]; then
                if [ $CMAKE_INPUTS_READ -eq 0 ]; then
                    read_cmake_inputs
                fi
                add_build_refs "$CMAKE_CONFIGURE_STAMP"
            fi
            ;;
        CMakeLists.txt|*/CMakeLists.txt|*.cmake|cmake/*|*.in)
            # only a file that CMake read when it configured the build (see read_cmake_inputs()): not a file of cmake/
            # that only a tool reads, such as cmake/module-api-headers.txt (issue #7900)
            if cmake_read_file "$1"; then
                add_build_refs "$CMAKE_CONFIGURE_STAMP"
            fi
            # and the stamps of the custom commands that depend on it or run it: a script that the build runs, such as
            # cmake/QoreWriteAOTLinkConfig.cmake (issue #7902)
            add_command_outputs "$1"
            ;;
        qlib/*.qm|qlib/*.qc)
            ref_module=${1#qlib/}
            ref_module=${ref_module%%/*}
            ref_module=${ref_module%.qm}
            ref_module=${ref_module%.qc}
            ref_qmod=`qlib_module_qmod "$ref_module"`
            if [ -n "$ref_qmod" ]; then
                add_build_refs "$ref_qmod"
            fi
            ;;
        lib/*.c|lib/*.cc|lib/*.cpp)
            # in a build of this tree, a source that the compiler did not read for libqore is not in it; another
            # tree's build is compared for every source
            if [ "$same_tree" = 1 ]; then
                if [ $LIBQORE_SOURCES_READ -eq 0 ]; then
                    read_libqore_sources
                fi
                if [ $LIBQORE_DEPFILES -eq 1 ]; then
                    case "$LIBQORE_SOURCES" in
                        *"
$1
"*) ;;
                        *) return ;;
                    esac
                fi
            fi
            add_build_refs "$LIBQORE"
            ;;
        lib/*.h|lib/*.hpp|lib/*.qpp|lib/*.ypp|lib/*.lpp|lib/*.y|lib/*.l|lib/*.s|lib/*.S|lib/*.inc)
            add_build_refs "$LIBQORE"
            ;;
        include/*)
            BUILD_REFS_ANY=1
            add_build_refs "$LIBQORE" "$QORE_BUILD_DIR/qcc" "$QORE_BUILD_DIR/qore" "$QORE_BUILD_DIR/modules/"*/*.qmod
            ;;
        modules/*.c|modules/*.cc|modules/*.cpp|modules/*.h|modules/*.hpp|modules/*.qpp|modules/*.qm|modules/*.qc)
            ref_module=${1#modules/}
            ref_module=${ref_module%%/*}
            add_build_refs "$QORE_BUILD_DIR/modules/$ref_module/"*.qmod
            ;;
        examples/*)
            add_build_objects "$1"
            case "$1" in
                *.h|*.hpp|*.qpp)
                    if [ -z "$BUILD_REFS" ]; then
                        BUILD_REFS_ANY=1
                        add_build_objects "${1%/*}" directory
                        ref_module_dir=`example_module_dir "$1"`
                        if [ -n "$ref_module_dir" ]; then
                            add_module_objects "$ref_module_dir"
                        fi
                    fi
                    ;;
            esac
            ;;
        qcc-main.cpp) add_build_refs "$QORE_BUILD_DIR/qcc" ;;
        qr-*.cpp) add_build_refs "$QORE_BUILD_DIR/qr" ;;
        *-single-compilation-unit.cpp) ;;
        *.c|*.cc|*.cpp|*.h)
            add_build_refs "$QORE_BUILD_DIR/qore"
            if [ -z "$BUILD_REFS" ]; then
                add_build_refs "$LIBQORE"
            fi
            ;;
    esac
}

# Returns 0 if the build has the change of the given file by the times of the
# files in BUILD_REFS (see build_references())
build_has_change() {
    build_newer=0
    build_older=0
    while IFS= read -r build_ref; do
        if [ -z "$build_ref" ]; then
            continue
        fi
        if [ "$1" -nt "$build_ref" ]; then
            build_newer=1
        else
            build_older=1
        fi
    done <<BUILD_REFS_EOF
$BUILD_REFS
BUILD_REFS_EOF
    if [ $BUILD_REFS_ANY -eq 1 ]; then
        [ $build_older -eq 1 ]
    else
        [ $build_newer -eq 0 ]
    fi
}

check_build_matches_tree() {
    BUILD_HASH=`build_git_hash "$QORE"`
    BUILD_TREE_HASH=""
    if [ -z "$BUILD_HASH" ]; then
        build_mismatch "the build ($QORE) does not name the commit it was made from (qore --version shows no git hash)"
        return
    fi
    if [ -e "$QORE_SOURCE_DIR/.git" ]; then
        if ! command -v git > /dev/null 2>&1; then
            build_mismatch "the tree is a git working tree, but git is not installed to compare it with the build"
            return
        fi
        BUILD_TREE_HASH=`tree_git rev-parse --verify -q "HEAD^{commit}" 2>/dev/null`
        tree_git cat-file -e "$BUILD_HASH^{commit}" 2>/dev/null
        build_cat_file_rc=$?
        if build_check_killed $build_cat_file_rc; then
            BUILD_CHECK_ERROR="git was killed after $BUILD_CHECK_WAIT s (QORE_TEST_BUILD_CHECK_WAIT) while it looked for"
            BUILD_CHECK_ERROR="$BUILD_CHECK_ERROR the build's commit in the tree's repository: not a mismatch, the host or"
            BUILD_CHECK_ERROR="$BUILD_CHECK_ERROR its file system is slow or stalled"
            return
        fi
        if [ $build_cat_file_rc -ne 0 ]; then
            build_mismatch "the build's commit $BUILD_HASH is not in the tree's repository (the tree is at" \
                "${BUILD_TREE_HASH:-an unknown commit})"
            return
        fi
        # set -f: the pathspecs are not file name patterns for the shell; git's messages (a warning on a diff that
        # works) are no file names: they are shown only if the diff fails
        build_errors=`mktemp "${TMPDIR:-/tmp}/qore-build-check.XXXXXX"` || build_errors=/dev/null
        if [ "$build_errors" != /dev/null ]; then
            BUILD_CHECK_FILES="$BUILD_CHECK_FILES $build_errors"
        fi
        # core.checkStat=minimal, core.trustctime=false: a file is compared by its size and mtime, not by its owner,
        # inode and ctime.  A CI job runs chown -R on the tree before the tests, which changes the owner and the ctime
        # of every file, so that git's stat data of the index matched none and git read and hashed all of them (155
        # MB in 10,773 files), which took longer than the time limit on a loaded runner (qore#7615)
        set -f
        build_changes=`tree_git -c core.checkStat=minimal -c core.trustctime=false diff --name-only --no-renames \
            "$BUILD_HASH" -- $BUILD_INPUT_PATHSPECS 2>"$build_errors"`
        build_diff_rc=$?
        set +f
        build_diff_errors=`cat "$build_errors" 2>/dev/null`
        if [ "$build_errors" != /dev/null ]; then
            rm -f "$build_errors"
        fi
        if build_check_killed $build_diff_rc; then
            BUILD_CHECK_ERROR="git was killed after $BUILD_CHECK_WAIT s (QORE_TEST_BUILD_CHECK_WAIT) while it compared"
            BUILD_CHECK_ERROR="$BUILD_CHECK_ERROR the tree with it: not a mismatch, the host or its file system is slow or"
            BUILD_CHECK_ERROR="$BUILD_CHECK_ERROR stalled"
            return
        fi
        if [ $build_diff_rc -ne 0 ]; then
            build_mismatch "the tree cannot be compared with the build's commit $BUILD_HASH: $build_diff_errors"
            return
        fi
        if [ -z "$build_changes" ]; then
            return
        fi
        # a build configured from this tree: the files that it is newer than are in it
        build_source=`run_build_check sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$QORE_BUILD_DIR/CMakeCache.txt" \
            2>/dev/null`
        same_tree=0
        LIBQORE_SOURCES_READ=0
        CMAKE_INPUTS_READ=0
        if [ -n "$build_source" ] && [ "`physical_dir "$build_source"`" = "$QORE_SOURCE_DIR" ]; then
            same_tree=1
        fi
        stale=""
        stale_count=0
        while IFS= read -r path; do
            if [ -z "$path" ]; then
                continue
            fi
            # A file that is gone, in a build of this tree, is not compared (a directory's time is no build's: an
            # editor's file changes it).  Another build that has a file that the tree no longer has differs, if the
            # tests use what it makes from it.
            file=$QORE_SOURCE_DIR/$path
            if [ ! -e "$file" ] && [ $same_tree -eq 1 ]; then
                continue
            fi
            build_references "$path"
            if [ -z "$BUILD_REFS" ]; then
                continue
            fi
            if [ $same_tree -eq 1 ] && build_has_change "$file"; then
                continue
            fi
            stale_count=$((stale_count + 1))
            stale="$stale    $path
"
            # the first ten are enough to tell
            if [ $stale_count -ge 10 ]; then
                stale_count="10 or more"
                break
            fi
        done <<BUILD_CHANGES_EOF
$build_changes
BUILD_CHANGES_EOF
        if [ -n "$stale" ]; then
            if [ $same_tree -eq 1 ]; then
                build_mismatch "$stale_count file(s) of the build changed since the build was made (from commit" \
                    "$BUILD_HASH; the tree is at $BUILD_TREE_HASH); the first of them:"
            else
                build_mismatch "$stale_count file(s) of the build differ between the build's commit $BUILD_HASH" \
                    "and the tree (at $BUILD_TREE_HASH), and the build was not made from this tree; the first of them:"
            fi
            BUILD_MISMATCH="$BUILD_MISMATCH$stale"
        fi
    else
        marker=`grep -v '^#' "$QORE_SOURCE_DIR/.git-archive-revision" 2>/dev/null | head -1 | tr -d ' \t\r'`
        case "$marker" in
            *[!0-9a-f]*|"")
                build_mismatch "the tree has no git repository and no .git-archive-revision naming the commit it was" \
                    "made from (an archive that git makes has it), so it cannot be compared with the build's commit" \
                    "$BUILD_HASH"
                ;;
            *)
                BUILD_TREE_HASH=$marker
                if [ "$marker" != "$BUILD_HASH" ]; then
                    build_mismatch "the tree was made from commit $marker (.git-archive-revision), the build from" \
                        "$BUILD_HASH"
                fi
                ;;
        esac
    fi
}

# Prints the physical path of the given file, with the links that lead to it resolved (at most 32), or nothing if it
# does not exist; ls prints a link's target after "->" (BusyBox's readlink takes one file)
link_physical_file() {
    (
        file_path=$1
        file_links=0
        while [ -L "$file_path" ] && [ $file_links -lt 32 ]; do
            file_target=`ls -ld "$file_path" 2>/dev/null`
            file_target=${file_target##* -> }
            case "$file_target" in
                /*) file_path=$file_target ;;
                *) file_path=${file_path%/*}/$file_target ;;
            esac
            file_links=$((file_links + 1))
        done
        if [ -e "$file_path" ] && cd -P "${file_path%/*}" 2>/dev/null; then
            echo "$PWD/${file_path##*/}"
        fi
    )
}

# Checks the qcc and the .qmod files that the tests use (see above).  The links of qlib are checked as the module loader
# uses them (qore#7030, lib/ModuleManager.cpp qore_own_build_qmod()): when the directory of the run's libqore has a
# CMakeCache.txt (a regular file) whose CMAKE_HOME_DIRECTORY's qlib is this tree's qlib (both physically), the loader
# does not load a link of this tree's qlib to the module at the same path in a qlib-qmod directory (qlib/<name>.qmod to
# <dir>/qlib-qmod/<name>.qmod, qlib/<name>/<name>.qmod to <dir>/qlib-qmod/<name>/<name>.qmod), whichever build that is:
# it loads libqore's own build's module instead, or none, so such a link is not checked.  Otherwise (the libqore of
# another tree's build, a libqore without CMakeCache.txt next to it, such as an installed one or one in a directory of
# each configuration, build/Release/) the loader follows every link, and every link is checked.
check_build_parts() {
    if [ -z "$BUILD_HASH" ]; then
        return
    fi
    test_qcc=`tests_qcc`
    if [ -n "$test_qcc" ]; then
        check_companion_build "the qcc that the tests use ($test_qcc)" "`dirname "$test_qcc"`"
    fi
    if [ -n "$BUILD_QMOD_DIR" ]; then
        check_companion_build "the .qmod files in $BUILD_QMOD_DIR" "`dirname "$BUILD_QMOD_DIR"`"
    fi
    # whether the loader replaces the links of this tree's qlib (see above): by the directory of the file of the run's
    # libqore (LIBQORE_BINARY may be a link into another directory)
    loader_replaces_links=0
    libqore_build=`link_physical_file "$LIBQORE"`
    libqore_build=${libqore_build%/*}
    if [ -n "$libqore_build" ] && [ -f "$libqore_build/CMakeCache.txt" ]; then
        libqore_source=`run_build_check sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' \
            "$libqore_build/CMakeCache.txt" 2>/dev/null | head -1`
        if [ -n "$libqore_source" ] \
                && [ "`physical_dir "$libqore_source/qlib"`" = "`physical_dir "$QORE_SOURCE_DIR/qlib"`" ]; then
            loader_replaces_links=1
        fi
    fi
    # The builds that the links to .qmod files in the tree's qlib (at any depth, as the loader finds them) lead to, each
    # once: ls prints each link and its target, after "->" (BusyBox's readlink takes one file).  A link's target is
    # taken as the loader takes it: the physical path of the file that the link resolves to, or, if that does not
    # exist, the link's own target, relative to the link's directory.  A link of this tree's qlib, qlib/<path>, to
    # <dir>/qlib-qmod/<path> is not checked when the loader replaces it (see above), also not one into the run's own
    # build, whose modules are checked as the build's (BUILD_QMOD_DIR).  The build of any other link is the directory
    # above its target's qlib-qmod, or above the target's directory.  The cd commands run in the pipeline's subshell,
    # which leaves the runner's directory as it is, and cost no process for each link.
    qmod_link_dirs=`find "$QORE_SOURCE_DIR/qlib" -name '*.qmod' -type l -exec ls -ld {} + 2>/dev/null \
        | while IFS= read -r qmod_line; do
            qmod_link=${qmod_line% -> *}
            qmod_link=$QORE_SOURCE_DIR/qlib/${qmod_link#*"$QORE_SOURCE_DIR/qlib/"}
            qmod_target=${qmod_line##* -> }
            qmod_rel=${qmod_link#"$QORE_SOURCE_DIR/qlib/"}
            qmod_dir=${qmod_link%/*}
            case "$qmod_target" in
                /*) qmod_full=$qmod_target ;;
                *) qmod_full=$qmod_dir/$qmod_target ;;
            esac
            qmod_resolved=$(link_physical_file "$qmod_full")
            if [ -n "$qmod_resolved" ]; then
                qmod_full=$qmod_resolved
            fi
            if [ $loader_replaces_links -eq 1 ]; then
                case "$qmod_full" in
                    */qlib-qmod/"$qmod_rel") continue ;;
                esac
            fi
            case "$qmod_full" in
                */qlib-qmod/*) echo "${qmod_full%%/qlib-qmod/*}" ;;
                *) echo "${qmod_full%/*/*}" ;;
            esac
        done | sort -u`
    if [ -n "$qmod_link_dirs" ]; then
        while IFS= read -r qmod_build; do
            check_companion_build "the qlib .qmod links into $qmod_build" "$qmod_build"
        done <<QMOD_LINKS_EOF
$qmod_link_dirs
QMOD_LINKS_EOF
    fi
}

# Checks that the build matches the tree (see above); ends the run on a mismatch, unless it is allowed
check_build() {
    check_build_matches_tree
    # a comparison that did not finish in time says nothing about the build: it ends the run with a code of its own
    # (75, EX_TEMPFAIL: run again), which is no mismatch (qore#7615)
    if [ -n "$BUILD_CHECK_ERROR" ]; then
        echo "*** BUILD CHECK FAILED: the tree could not be compared with the build's commit ${BUILD_HASH:-unknown}:" \
            "$BUILD_CHECK_ERROR ***"
        if [ "$QORE_TEST_ALLOW_BUILD_MISMATCH" = 1 ]; then
            echo "*** the tests run all the same: QORE_TEST_ALLOW_BUILD_MISMATCH=1 ***"
        else
            echo "*** run the tests again, or with a larger QORE_TEST_BUILD_CHECK_WAIT; QORE_TEST_ALLOW_BUILD_MISMATCH=1" \
                "runs them without the comparison. Exiting. ***"
            exit 75
        fi
    fi
    check_build_parts
    if [ -z "$BUILD_MISMATCH" ]; then
        return
    fi
    echo "*** MISMATCH: the build does not match the tree: the tests would run with a build made from other" \
        "sources (build: $QORE, commit ${BUILD_HASH:-unknown}; tree: $QORE_SOURCE_DIR, commit" \
        "${BUILD_TREE_HASH:-unknown}):"
    printf '%s' "$BUILD_MISMATCH"
    if [ "$QORE_TEST_ALLOW_BUILD_MISMATCH" = 1 ]; then
        echo "*** the tests run all the same: QORE_TEST_ALLOW_BUILD_MISMATCH=1 ***"
    else
        echo "*** rebuild, or test the tree the build was made from; QORE_TEST_ALLOW_BUILD_MISMATCH=1 runs the tests" \
            "all the same. Exiting. ***"
        exit 1
    fi
}

export LD_LIBRARY_PATH=$QORE_LIB_PATH
TEST_MODULE_DIRS=""
if [ -n "$BUILD_QMOD_DIR" ]; then
    TEST_MODULE_DIRS="$BUILD_QMOD_DIR"
fi
if [ -n "$BUILD_MODULE_DIRS" ]; then
    if [ -n "$TEST_MODULE_DIRS" ]; then
        TEST_MODULE_DIRS="$TEST_MODULE_DIRS:$BUILD_MODULE_DIRS"
    else
        TEST_MODULE_DIRS="$BUILD_MODULE_DIRS"
    fi
fi
# Print the existing directories under the source or build root, in search order. Resolve relative paths here,
# before the runner enters the test directories. Resolve symlinks and .. before checking the directory boundary.
in_tree_search_path() (
    remaining=$1
    filtered=
    while [ -n "$remaining" ]; do
        entry=${remaining%%:*}
        case "$remaining" in
            *:*) remaining=${remaining#*:} ;;
            *) remaining= ;;
        esac
        [ -n "$entry" ] || continue
        case "$entry" in
            /*) ;;
            *) entry=$QORE_SOURCE_DIR/$entry ;;
        esac
        dir=$(CDPATH= cd -P "$entry" 2>/dev/null && pwd -P) || continue
        case "$dir/" in
            "${QORE_SOURCE_DIR%/}/"*|"${QORE_BUILD_DIR%/}/"*) filtered=${filtered:+$filtered:}$dir ;;
        esac
    done
    printf '%s' "$filtered"
)

if [ "$QORE_TEST_ALLOW_EXTERNAL_INCLUDES" != 1 ] && [ -n "${QORE_INCLUDE_DIR+set}" ]; then
    QORE_INCLUDE_DIR=$(in_tree_search_path "$QORE_INCLUDE_DIR")
    if [ -z "$QORE_INCLUDE_DIR" ]; then
        unset QORE_INCLUDE_DIR
    fi
fi

# A configured build uses exactly its recorded paths. Older builds append their recorded paths to the caller's
# in-tree paths. A caller setting QORE_MODULE_DIR_ONLY explicitly supplies its own external paths in either case.
if [ -z "${QORE_MODULE_DIR_ONLY+set}" ]; then
    if [ -f "$QORE_BUILD_DIR/qore-external-module-dirs.txt" ] && \
            grep -q '^QORE_EXTERNAL_MODULE_DIRS:STRING=' "$QORE_BUILD_DIR/CMakeCache.txt" 2>/dev/null; then
        QORE_MODULE_DIR=$(cat "$QORE_BUILD_DIR/qore-external-module-dirs.txt")
        export QORE_MODULE_DIR_ONLY=1
    elif [ -n "$QORE_MODULE_DIR" ]; then
        QORE_MODULE_DIR=$(in_tree_search_path "$QORE_MODULE_DIR")
    fi
fi
if [ -n "$TEST_MODULE_DIRS" ]; then
    export QORE_MODULE_DIR=$TEST_MODULE_DIRS:$QORE_SOURCE_DIR/qlib${QORE_MODULE_DIR:+:$QORE_MODULE_DIR}
else
    export QORE_MODULE_DIR=$QORE_SOURCE_DIR/qlib${QORE_MODULE_DIR:+:$QORE_MODULE_DIR}
fi
# Older builds append their recorded paths after the caller directories.
# A caller that sets QORE_MODULE_DIR_ONLY supplies its own external paths (the CI jobs use a native module farm).
# The runtime treats even an empty QORE_MODULE_DIR_ONLY as set.
if [ -z "${QORE_MODULE_DIR_ONLY+set}" ] && [ -f "$QORE_BUILD_DIR/qore-external-module-dirs.txt" ]; then
    _external_module_dirs=`cat "$QORE_BUILD_DIR/qore-external-module-dirs.txt"`
    _old_ifs=$IFS
    IFS=:
    for _external_module_dir in $_external_module_dirs; do
        case ":$QORE_MODULE_DIR:" in
            *":$_external_module_dir:"*) ;;
            *)
                case "$QORE_MODULE_DIR" in
                    ""|*:) export QORE_MODULE_DIR=$QORE_MODULE_DIR$_external_module_dir ;;
                    *) export QORE_MODULE_DIR=$QORE_MODULE_DIR:$_external_module_dir ;;
                esac
                ;;
        esac
    done
    IFS=$_old_ifs
    unset _external_module_dirs _external_module_dir _old_ifs
fi
# Export build qore binary path so that tests spawning sub-processes (via backquote, etc.)
# use the same build binary rather than the system-installed qore.
export QORE_EXECUTABLE="$QORE"

# Every Valgrind started by a test reads VALGRIND_OPTS. Keep the caller's options last.
# --fair-sched=yes: Valgrind runs one thread at a time, and its default scheduler lets a thread that is ready to run
# keep the CPU, and a busy thread (the background LLVM compile of --exec-mode=jit) does release the big lock but often
# takes it straight back, so the threads that the test waits for starve, and waits of a few seconds fail that a native
# run completes in a millisecond (qore#8575, qore#8560).  The fair scheduler hands the CPU to the ready threads in turn; it does
# not cure valgrind's 20-50x slowdown, so a test may still lengthen or skip a short wait under valgrind.
# Oracle's legacy provider is unloaded before Memcheck reports its allocations at exit.
case ${QORE_DB_CONNSTR_ORACLE:-${QORE_DB_CONNSTR:-}} in
    oracle:*)
        VALGRIND_OPTS="--keep-debuginfo=yes --num-callers=36 --suppressions=$QORE_SOURCE_DIR/examples/test/valgrind-oracle-ic23.supp${VALGRIND_OPTS:+ $VALGRIND_OPTS}"
        ;;
esac
# qore#8693: glibc 2.38 to 2.41's __libc_freeres() unloads the dependencies of dlopen()ed modules (ONNX Runtime,
# libgomp) before the leak search; their entries in valgrind.supp name the unloaded objects, which needs
# --keep-debuginfo=yes.  Only there: elsewhere it would only cost memory and time (the debuginfo of every unloaded
# object is kept and searched).  A getconf that fails (musl, macOS) is not an affected glibc.  An option that is
# already given (the Oracle case, the caller's) is left alone.  The same check is in run-with-gate-env.sh.
case " ${VALGRIND_OPTS:-} " in
    *" --keep-debuginfo="*) ;;
    *)
        _glibc_version=`getconf GNU_LIBC_VERSION 2>/dev/null` || _glibc_version=
        case $_glibc_version in
            "glibc 2.38"|"glibc 2.38."*|"glibc 2.39"|"glibc 2.39."*|"glibc 2.40"|"glibc 2.40."*|"glibc 2.41"|"glibc 2.41."*)
                VALGRIND_OPTS="--keep-debuginfo=yes${VALGRIND_OPTS:+ $VALGRIND_OPTS}"
                ;;
        esac
        unset _glibc_version
        ;;
esac
export VALGRIND_OPTS="--fair-sched=yes --suppressions=$QORE_SOURCE_DIR/examples/test/valgrind.supp${VALGRIND_OPTS:+ $VALGRIND_OPTS}"

# Keep qore tests hermetic by default. Developer shells often have Qorus or
# application provider discovery configured, which can make negative provider
# lookup tests print unrelated module-load diagnostics.
if [ "${QORE_TEST_PRESERVE_PROVIDER_ENV}" != "1" ]; then
    unset QORE_DATA_PROVIDERS
    unset QORE_PROVIDER_INDEX_DIR
fi

# Remove ambient cloud/LLM provider credential variables for every test unless
# QORE_TEST_LIVE_PROVIDERS explicitly enables that provider (qore#9108).
# The variable list is shared with examples/test/LiveProviderTest.qm.
live_provider_enabled() {
    _lp_prov=$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')
    _lp_opt=$(printf '%s' "${QORE_TEST_LIVE_PROVIDERS:-}" | tr '[:upper:]' '[:lower:]' | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')
    [ -n "$_lp_opt" ] || return 1
    if [ "$_lp_opt" = "1" ] || [ "$_lp_opt" = "all" ]; then
        return 0
    fi
    _lp_rest="${_lp_opt},"
    while [ -n "$_lp_rest" ]; do
        _lp_id=${_lp_rest%%,*}
        _lp_rest=${_lp_rest#*,}
        _lp_id=$(printf '%s' "$_lp_id" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')
        if [ "$_lp_id" = "$_lp_prov" ]; then
            return 0
        fi
    done
    return 1
}

clear_ambient_provider_env() {
    _lp_ambient_file="$QORE_SOURCE_DIR/examples/test/live-provider-ambient-vars.txt"
    if [ ! -f "$_lp_ambient_file" ]; then
        _lp_script_dir=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
        if [ -n "$_lp_script_dir" ] && [ -f "$_lp_script_dir/examples/test/live-provider-ambient-vars.txt" ]; then
            _lp_ambient_file="$_lp_script_dir/examples/test/live-provider-ambient-vars.txt"
        fi
    fi
    if [ ! -f "$_lp_ambient_file" ]; then
        echo "ERROR: ambient provider credential list not found: $_lp_ambient_file" >&2
        exit 1
    fi
    while IFS= read -r _lp_line || [ -n "$_lp_line" ]; do
        case "$_lp_line" in
            ""|\#*) continue ;;
        esac
        set -- $_lp_line
        _lp_action=$1
        _lp_provider=$2
        _lp_entry=$3
        case "$_lp_action" in
            \#*|"") continue ;;
        esac
        if live_provider_enabled "$_lp_provider"; then
            continue
        fi
        case "$_lp_action" in
            unset)
                unset "$_lp_entry"
                ;;
            set)
                _lp_var=${_lp_entry%%=*}
                _lp_val=${_lp_entry#*=}
                export "$_lp_var=$_lp_val"
                ;;
            *)
                echo "ERROR: invalid entry in $_lp_ambient_file: $_lp_line" >&2
                exit 1
                ;;
        esac
    done < "$_lp_ambient_file"
    unset _lp_ambient_file _lp_script_dir _lp_line _lp_action _lp_provider _lp_entry _lp_var _lp_val _lp_prov _lp_opt _lp_id _lp_rest
}
clear_ambient_provider_env

if [ $MEASURE_TIME -eq 1 ]; then
    # Test time commands.
    TIME_OK=0
    TIME_BIN=""
    TIME_CMD=""
    TIME_FORMAT="-------------------------------------\nUserTime: %U\nSystemTime: %S\nWallClockTime: %e\nMinorPageFaults: %R\nMajorPageFaults: %F\nAverageSharedTextSize: %X\nAverageUnsharedDataSize: %D\nAverageStackSize: %p\nAverageTotalSize: %K\nMaximumResidentSetSize: %M\nAverageResidentSetSize: %t\nFilesystemInputs: %I\nFilesystemOutputs: %O\nSocketMessagesSent: %s\nSocketMessagesReceived: %r\nExitStatus: %x"

    test_time() {
        TIME_CMD="$TIME_BIN -f \"$TIME_FORMAT\""
        eval $TIME_CMD ls / >/dev/null 2>&1
        TIME_OK=$?
    }

    TIME_BINS=${QORE_TEST_TIME_BINS-"time /usr/bin/time /bin/time `which time 2>/dev/null`"}
    for tm in $TIME_BINS; do
        TIME_BIN=$tm
        test_time
        if [ $TIME_OK -eq 0 ]; then
            break
        fi
        TIME_CMD=""
    done

    # without a time program, the shell's time keyword, if the shell has one (dash, the /bin/sh of Debian and Ubuntu,
    # has none: no time is reported then); a keyword is not a program, so it must come before the timeout command,
    # which can only run programs (TIME_KEYWORD)
    TIME_KEYWORD=0
    if [ "$TIME_CMD" = "" ] && (eval "time -p true") >/dev/null 2>&1; then
        TIME_CMD="time -p"
        TIME_KEYWORD=1
    fi
fi

# Put the libqore directory at the front of LD_LIBRARY_PATH only for build-tree
# binaries so they pick up the matching build libqore.so before any installed
# copy.  For installed/system binaries, do not prepend system library dirs:
# doing so can override the loader's normal dependency order for libraries such
# as ngtcp2/nghttp3/OpenSSL and mix incompatible stacks.
LIBQORE_DIR=$(dirname "$LIBQORE")
if [ "$QORE_IS_BUILD_TREE" = "1" ]; then
    export LD_LIBRARY_PATH="${LIBQORE_DIR}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
else
    case "$LIBQORE_DIR" in
        /lib|/lib/*|/usr/lib|/usr/lib/*) ;;
        *)
            case ":$LD_LIBRARY_PATH:" in
                *":$LIBQORE_DIR:"*) ;;
                *) export LD_LIBRARY_PATH="${LD_LIBRARY_PATH}${LD_LIBRARY_PATH:+:}${LIBQORE_DIR}" ;;
            esac
            ;;
    esac
fi

# Prints a datasource string with its password replaced by "****", for logs that others can read (CI job logs)
# The string is split as parseDatasource() splits it: an option string ("{...}") at the end is kept as is, the
# driver name ends at the first ':', the user name at the first '/' and the password at the last '@'
mask_connstr() {
    _cs=$1
    _opts=""
    case "$_cs" in
        *\{*\})
            _opts="{${_cs##*\{}"
            _cs=${_cs%\{*}
            ;;
    esac
    printf '%s%s\n' "$(printf '%s\n' "$_cs" | sed -e 's|^\(\([^:/@%]*:\)\{0,1\}[^/]*\)/.*@|\1/****@|')" "$_opts"
}

print_settings() {
    echo "Using qore: $QORE"
    echo "Using libqore: $LIBQORE"
    echo "Debug statements: $test_debug"
    echo "QORE_INCLUDE_DIR=$QORE_INCLUDE_DIR"
    echo "QORE_MODULE_DIR=$QORE_MODULE_DIR"
    echo "LD_PRELOAD=$LD_PRELOAD"
    echo "LD_LIBRARY_PATH=$LD_LIBRARY_PATH"
    echo "QORE_DB_CONNSTR: $(mask_connstr "${QORE_DB_CONNSTR}")"
    echo "QORE_DB_CONNSTR_FREETDS: $(mask_connstr "${QORE_DB_CONNSTR_FREETDS}")"
    echo "QORE_DB_CONNSTR_MYSQL: $(mask_connstr "${QORE_DB_CONNSTR_MYSQL}")"
    echo "QORE_DB_CONNSTR_PGSQL: $(mask_connstr "${QORE_DB_CONNSTR_PGSQL}")"
    echo "QORE_DB_CONNSTR_ORACLE: $(mask_connstr "${QORE_DB_CONNSTR_ORACLE}")"
    # Mask credentials in REDIS_URL (replace user:pass@ with ***@)
    echo "REDIS_URL: $(echo "${REDIS_URL}" | sed 's|://[^@]*@|://***@|')"

    if [ $MEASURE_TIME -eq 1 ]; then
        printf "TIME_CMD: %s\n" "$TIME_CMD"
    fi
    echo
}

# With no test to run, print the settings and stop before checking the build or setting up core dumps.
# In particular, a slow git diff must not time out the nested run of run-tests-credentials.qtest (#7255).
if [ $TEST_COUNT -eq 0 ]; then
    print_settings
    echo "ERROR: no tests found to run" >&2
    exit 1
fi

# the build must match the tree, before anything runs: with the library path that the tests get (see above)
# the check's temporary files (see read_libqore_sources() and check_build_matches_tree()) are removed if a signal ends
# the run during the check, which comes before the runner's own traps are set
BUILD_CHECK_FILES=""
# the run is ended by the signal itself, so that its caller sees why (see runner_signaled())
for build_check_signal in HUP INT TERM; do
    trap "rm -f \$BUILD_CHECK_FILES; trap - $build_check_signal; kill -$build_check_signal \$\$" $build_check_signal
done
check_build
trap - HUP INT TERM

# The children of the tests run the interpreter of the run (QORE_BINARY): QORE_BIN, which TestInterpreter.qm takes
# first, is for a test run without this script, and one left in the environment would run another qore (#7029)
unset QORE_BIN

# On macOS the dynamic loader ignores LD_LIBRARY_PATH: a program finds libqore through the directories recorded in it
# (LC_RPATH), and a program that qcc compiles records the directory of the libqore that qcc loaded (or QORE_LIBDIR,
# checked above).  DYLD_LIBRARY_PATH would not help, as macOS removes it from the environment of a protected program
# (/bin/sh, /usr/bin/env, perl), which its children then do not get.  So the qore and the qcc that the tests use must
# load the build's libqore by themselves: one from a build directory copied from another tree loads the other tree's,
# and a qcc selected from another build or installation compiles programs that load its own. A run with a build
# refuses them (#7029). It also refuses scripts and programs that do not report the libqore they load. A libqore
# that is not a Mach-O library (it exists, see above) is a stand-in that no program can load (the runner's checkers),
# and is not checked.
if [ "$QORE_IS_BUILD_TREE" = "1" ] && [ "`uname -s`" = "Darwin" ] && is_macho "$LIBQORE"; then
    EXPECTED_LIBQORE=`physical_file "$LIBQORE" || echo "$LIBQORE"`
    check_loaded_libqore "the qore of the run ($QORE)" "$QORE"
    tests_qcc_hint=" Build the build's qcc (cmake --build <build> --target qcc), or name a qcc that loads the"\
" build's libqore in QCC, QORE_QCC, QORE_QCC_EXECUTABLE or QCC_BIN."
    test_qcc=`tests_qcc`
    if [ -n "$test_qcc" ]; then
        check_loaded_libqore "the qcc that the tests use ($test_qcc)" "$test_qcc" "$tests_qcc_hint"
    fi
    unset test_qcc tests_qcc_hint
fi

# Enable core dumps for crash diagnostics
ulimit -c unlimited 2>/dev/null
CORE_ULIMIT=$(ulimit -c 2>/dev/null)
echo "Core dump ulimit: ${CORE_ULIMIT:-unknown}"
# Create a directory for core dumps (used as CI artifact)
# Use a path relative to the project root so GitLab can collect it as an artifact
CORE_DIR="${CORE_DIR:-./crash-dumps}"
mkdir -p "$CORE_DIR" 2>/dev/null
CORE_DIR_ABS=$(cd "$CORE_DIR" && pwd)
# Try to set core pattern to write cores to our directory (may fail in containers).  Not in a CI job: Linux has one
# core pattern for the whole machine, which a CI job shares with the other jobs on its node, and a path in this tree
# does not exist in their containers, so their cores would be lost; the CI scripts set the pattern every job on the
# node sets (examples/test/docker_test/ci-core-capture.sh), and the cores are found below where it puts them.
CORE_PATTERN_SET=0
# The write itself tells whether the pattern was set: "-w" is true for root also where /proc/sys is read-only (a
# container), and the write then fails
if [ -z "$CI" ] && [ -w /proc/sys/kernel/core_pattern ] \
    && { echo "$CORE_DIR_ABS/core.%e.%p" > /proc/sys/kernel/core_pattern; } 2>/dev/null; then
    CORE_PATTERN_SET=1
fi
# Also try sysctl (works on some systems where /proc write fails)
if [ -z "$CI" ] && [ $CORE_PATTERN_SET -eq 0 ]; then
    sysctl -w "kernel.core_pattern=$CORE_DIR_ABS/core.%e.%p" 2>/dev/null && CORE_PATTERN_SET=1
fi
# macOS writes cores to kern.corefile (/cores/core.%P), which only root can write, so a crashing test left no
# core and no backtrace.  Only on disposable CI machines, where the system-wide setting does not outlive the job.
if [ $CORE_PATTERN_SET -eq 0 ] && [ "$(uname -s)" = "Darwin" ] && [ -n "$CI" ] && sudo -n true 2>/dev/null; then
    sudo -n sysctl -w "kern.corefile=$CORE_DIR_ABS/core.%P" > /dev/null 2>&1 && CORE_PATTERN_SET=1
    echo "kern.corefile: $(sysctl -n kern.corefile 2>/dev/null)"
fi
# Show the actual core pattern so we know where cores will land
if [ -f /proc/sys/kernel/core_pattern ]; then
    KERN_CORE_PATTERN=$(cat /proc/sys/kernel/core_pattern 2>/dev/null)
    echo "kernel.core_pattern: $KERN_CORE_PATTERN"
    if echo "$KERN_CORE_PATTERN" | grep -q '^|'; then
        echo "WARNING: core_pattern pipes to a program; cores may not be saved to disk"
    fi
fi

# OBS keeps core files under an absolute kernel pattern such as /.build/cores/%p.
# Derive a find(1) name pattern without eval, and only inspect files newer than
# the current test. Never mistake an earlier test's core for the current failure.
SYSTEM_CORE_DIR=""
SYSTEM_CORE_NAME=""
case "$KERN_CORE_PATTERN" in
    /*)
        SYSTEM_CORE_DIR=$(dirname "$KERN_CORE_PATTERN")
        case "$SYSTEM_CORE_DIR" in
            *%*) SYSTEM_CORE_DIR="" ;; # Dynamic directory components cannot be resolved here.
            *)
                SYSTEM_CORE_NAME=$(basename "$KERN_CORE_PATTERN" | awk '
                    {
                        for (i = 1; i <= length($0); ++i) {
                            c = substr($0, i, 1)
                            if (c == "%" && i < length($0)) {
                                n = substr($0, i + 1, 1)
                                if (n == "%") { printf "%%"; ++i; continue }
                                if (n ~ /[[:alpha:]]/) { printf "*"; ++i; continue }
                            }
                            if (c == "*" || c == "?" || c == "[" || c == "]" || c == "\\") {
                                printf "\\"
                            }
                            printf "%s", c
                        }
                    }')
                ;;
        esac
        ;;
esac

# the directories searched for the core of a test, in the order they are searched
CORE_SEARCH_DIRS='"$CORE_DIR_ABS" "$SYSTEM_CORE_DIR" . /tmp /var/lib/apport/coredump /var/crash'

# prints the find(1) name pattern of the core files in the given search directory
core_search_name() {
    if [ "$1" = "$SYSTEM_CORE_DIR" ]; then
        printf '%s\n' "$SYSTEM_CORE_NAME"
    elif [ "$1" = /var/crash ]; then
        printf '%s\n' '*.crash'
    else
        printf '%s\n' 'core*'
    fi
}

# prints the core files in the search directories, in the order they are searched
list_test_cores() {
    eval "set -- $CORE_SEARCH_DIRS"
    for CORE_SEARCH_DIR in "$@"; do
        if [ -n "$CORE_SEARCH_DIR" ] && [ -d "$CORE_SEARCH_DIR" ]; then
            find "$CORE_SEARCH_DIR" -maxdepth 1 -type f -name "$(core_search_name "$CORE_SEARCH_DIR")" -print \
                2>/dev/null
        fi
    done
}

# Prints the cores in the given search directory (the arguments: the directory and the find(1) name pattern of its
# cores) that the current test may have left: the files written after the test started, then those that did not exist
# before the test (TEST_CORES_BEFORE), as BusyBox find (Alpine) compares whole seconds and so does not find a core
# written in the second the test started
list_new_test_cores() {
    {
        find "$1" -maxdepth 1 -type f -name "$2" -newer "$TEST_START_MARKER" -print 2>/dev/null
        find "$1" -maxdepth 1 -type f -name "$2" -print 2>/dev/null | awk -v before="$TEST_CORES_BEFORE" \
            'BEGIN { while ((getline f < before) > 0) seen[f] = 1 } !($0 in seen)'
    } | awk '!($0 in listed) { listed[$0] = 1; print }'
}

# Returns success if the given core is of a process of the current test: the test, and every process it starts and
# those start, have QORE_TEST_PROCESS_MARK=<the test's mark> in their environment (see run_test()), which a core holds
# as a string of its own (an environment entry ends with a NUL byte)
core_has_test_mark() {
    LC_ALL=C tr -c 'A-Za-z0-9_=.' '\n' < "$1" 2>/dev/null | grep -qxF "QORE_TEST_PROCESS_MARK=$TEST_PROCESS_MARK"
}

# The bound in seconds of a debugger run that prints the stacks of a test: a debugger can hang (debuginfod lookups, a
# damaged core), and must not hang the run (qore#6893)
DEBUGGER_TIMEOUT=${QORE_TEST_DEBUGGER_TIMEOUT:-120}

# Runs the debugger command given after the bound in seconds, ending it when the bound has passed (TIMEOUT_CMD, with
# SIGKILL 10 s after its signal); its output says if it did
run_debugger() {
    _bound=$1
    shift
    if [ -z "$TIMEOUT_CMD" ]; then
        "$@"
        return
    fi
    $TIMEOUT_CMD -k 10 $_bound "$@"
    _debugger_exit=$?
    # GNU timeout: 124, or 137 after the SIGKILL; BusyBox timeout: 143 (SIGTERM)
    case $_debugger_exit in
        124|137|143) echo "*** the debugger did not end within $_bound s; it was ended ***" ;;
    esac
    return $_debugger_exit
}

# Prints the path of the program that left the given core, or nothing if it is no longer there: the mapped file that
# holds the entry point of the program (AT_ENTRY).  It is not always the first one: with an unlimited stack, Linux maps
# the libraries below the program.  gdb 15 does not find the program itself, and prints only "??" frames without it
core_program() {
    _program=$(run_debugger $DEBUGGER_TIMEOUT gdb -nx -batch -ex "info auxv" -ex "info proc mappings" -c "$1" \
        2>/dev/null | awk '
            # the digits of an address, all of the same length, so that they compare as text
            function digits(a) {
                a = tolower(substr(a, 3))
                while (length(a) < 16) { a = "0" a }
                return "x" a
            }
            $2 == "AT_ENTRY" { entry = digits($NF); next }
            entry != "" && $1 ~ /^0x/ && $2 ~ /^0x/ && (n = index($0, " /")) {
                if (digits($1) <= entry && entry < digits($2)) { print substr($0, n + 1); exit }
            }')
    # gdb 17 pads the paths with blanks: the path as it is printed first, as a name can end with a blank
    if [ ! -f "$_program" ]; then
        _program=$(printf '%s\n' "$_program" | sed 's/[[:blank:]]*$//')
    fi
    if [ -f "$_program" ] && [ -x "$_program" ]; then
        printf '%s\n' "$_program"
    fi
}

# Sets CORE_FILE to the core the current test left (see list_new_test_cores())
find_test_core() {
    CORE_FILE=""
    eval "set -- $CORE_SEARCH_DIRS"
    for CORE_SEARCH_DIR in "$@"; do
        if [ -z "$CORE_SEARCH_DIR" ] || [ ! -d "$CORE_SEARCH_DIR" ]; then
            continue
        fi
        NEW_CORES=$(list_new_test_cores "$CORE_SEARCH_DIR" "$(core_search_name "$CORE_SEARCH_DIR")")
        if [ -z "$NEW_CORES" ]; then
            continue
        fi
        # Other programs, and tests that run at the same time (TEST_JOBS > 1), write their cores to the same places
        # (a kernel core directory can be shared, e.g. /tmp), so a new core is the test's only when its name has the
        # process ID of the test as a part of its own (core.%e.%p.%t on Linux CI, core.%P on macOS CI), or when it
        # holds the test's mark: the core of a process that the test started.  A new core that is neither is not the
        # test's, also in a serial run: no core is reported then, rather than another program's (qore#6893)
        if [ -n "$TEST_PID" ]; then
            CORE_FILE=$(printf '%s\n' "$NEW_CORES" | awk -v pid="$TEST_PID" \
                '{ n = split($0, path, "/"); m = split(path[n], part, ".") }
                { for (j = 2; j <= m; ++j) { if (part[j] == pid) { print; exit } } }')
        fi
        if [ -z "$CORE_FILE" ]; then
            while IFS= read -r core; do
                if core_has_test_mark "$core"; then
                    CORE_FILE=$core
                    break
                fi
            done <<EOF
$NEW_CORES
EOF
        fi
        if [ -n "$CORE_FILE" ]; then
            break
        fi
    done
}

# Prints the name of the given test in the names of its files in CORE_DIR: its path in the test tree with '_' for '/',
# as tests in different directories can have the same file name
test_artifact_name() {
    _name=${1#./}
    _name=${_name#examples/test/}
    _name=${_name%.qtest}
    printf '%s\n' "$_name" | tr '/' '_'
}

# The pipes the output of the tests goes to (Linux only): a CI job reads its output through a pipe and ends only when
# no process holds it any more.  run_tests.sh and the processes that started it hold them as they should.
TEST_OUTPUT_PIPES=""
RUN_TESTS_ANCESTORS=""
if [ -r /proc/self/stat ]; then
    for fd in 1 2; do
        target=`readlink /proc/$$/fd/$fd 2>/dev/null`
        case "$target" in
            pipe:*) TEST_OUTPUT_PIPES="$TEST_OUTPUT_PIPES $target" ;;
        esac
    done
    RUN_TESTS_ANCESTORS=$$
    ancestor=$$
    while [ "$ancestor" -gt 1 ]; do
        ancestor=`awk '/^PPid:/ { print $2 }' /proc/$ancestor/status 2>/dev/null`
        if [ -z "$ancestor" ]; then
            break
        fi
        RUN_TESTS_ANCESTORS="$RUN_TESTS_ANCESTORS $ancestor"
    done
fi

# qore_ci_running_processes(): tells the processes a test left running from a BusyBox timeout watcher and from one
# that has ended meanwhile
. "$BASE_TEST_PATH/docker_test/ci-job-processes.sh"

# Prints the processes that descend from the given process (this runner by default; Linux only): its children,
# theirs, and so on.  Each status file is read with getline, which skips one that is gone (a process that ended
# during the scan): awk given them as input files would end at a missing one, and print nothing.  /proc is
# QORE_TEST_PROC if set, for the tests of run_tests.sh.
runner_descendants() {
    awk -v root=${1:-$$} -v proc="${QORE_TEST_PROC:-/proc}" 'BEGIN {
        for (i = 1; i < ARGC; ++i) {
            f = ARGV[i]
            pid = substr(f, length(proc) + 2)
            sub(/\/status$/, "", pid)
            while ((getline line < f) > 0) {
                if (line ~ /^PPid:/) {
                    split(line, field)
                    parent[pid] = field[2]
                    break
                }
            }
            close(f)
        }
        found[root] = 1
        # each pass adds the children of the processes found so far, until a pass adds none
        do {
            added = 0
            for (p in parent) {
                if (!(p in found) && (parent[p] in found)) {
                    found[p] = 1
                    added = 1
                }
            }
        } while (added)
        for (p in found) {
            if (p != root) {
                printf "%s ", p
            }
        }
        exit
    }' "${QORE_TEST_PROC:-/proc}"/[0-9]*/status 2>/dev/null
}

# Formats a safe one-line description of an owned process (never reading foreign environments or full command lines):
# prints comm, plus the script basename only when comm is "qore".
format_owned_process() {
    fop_pid=$1
    fop_ppid=""
    fop_comm=""
    fop_age=""
    if [ -r "/proc/$fop_pid/stat" ]; then
        fop_stat=`cat "/proc/$fop_pid/stat" 2>/dev/null`
        if [ -n "$fop_stat" ]; then
            fop_comm=${fop_stat#*(}
            fop_comm=${fop_comm%)*}
            fop_rest=${fop_stat##*) }
            fop_ppid=`printf '%s\n' "$fop_rest" | awk '{ print $2 }'`
            fop_start=`printf '%s\n' "$fop_rest" | awk '{ print $20 }'`
            fop_up=`awk '{ print $1 }' /proc/uptime 2>/dev/null`
            fop_hz=`getconf CLK_TCK 2>/dev/null`
            if [ -n "$fop_start" ] && [ -n "$fop_up" ]; then
                fop_age=`awk -v u="$fop_up" -v s="$fop_start" -v hz="${fop_hz:-100}" 'BEGIN { a = int(u - s / hz); if (a < 0) a = 0; printf "%ds", a }'`
            fi
        fi
        if [ "$fop_comm" = qore ] && [ -r "/proc/$fop_pid/cmdline" ]; then
            fop_script=`tr '\0' '\n' < "/proc/$fop_pid/cmdline" 2>/dev/null | awk '
                NR == 1 { next }
                /^-/{ next }
                /\.(qtest|q|qr)$/ { n = split($0, a, "/"); print a[n]; exit }
                first == "" { n = split($0, a, "/"); first = a[n] }
                END { if (first != "") print first }'`
            if [ -n "$fop_script" ]; then
                fop_comm="qore ($fop_script)"
            fi
        fi
    else
        fop_ps=`ps -o ppid= -o etime= -o comm= -p "$fop_pid" 2>/dev/null`
        if [ -n "$fop_ps" ]; then
            read -r fop_ppid fop_age fop_comm <<EOF
$fop_ps
EOF
            fop_comm=${fop_comm##*/}
        fi
    fi
    printf 'pid %s (ppid %s, age %s, comm %s, test %s)' \
        "$fop_pid" "${fop_ppid:-?}" "${fop_age:-?}" "${fop_comm:-?}" "${test:-?}"
}

# Sets TEST_SURVIVORS to the processes the current test started that are still running (fallback when the per-test
# subreaper helper is not active).  Inspects ONLY descendants of this runner shell (walking /proc/[0-9]*/status PPid)
# and members of the test's own process group (pgid == TEST_PID); NEVER reads /proc/*/environ or foreign processes.
# SURVIVORS_NOTED: the "mark/pid" of each process that has been noted as excused
SURVIVORS_NOTED=""
find_test_survivors() {
    TEST_SURVIVORS=""
    if [ ! -r /proc/self/stat ]; then
        return
    fi
    test_outputs="$TEST_OUTPUT_PIPES"
    if [ -n "$TEST_LOG" ]; then
        test_outputs="$TEST_LOG"
    fi
    # Owned candidates ONLY: descendants of this runner shell + members of TEST_PID's own process group.
    cand_desc=`runner_descendants "$RUNNER_SHELL_PID"`
    cand_group=""
    if [ -n "$TEST_PID" ]; then
        cand_group=`awk -v grp="$TEST_PID" 'BEGIN {
            for (i = 1; i < ARGC; ++i) {
                f = ARGV[i]
                if ((getline line < f) > 0) {
                    last = 0
                    while ((j = index(substr(line, last + 1), ")")) > 0) {
                        last += j
                    }
                    split(substr(line, last + 2), field, " ")
                    if (field[3] == grp && field[1] != "Z" && field[1] != "X" && field[1] != "x") {
                        pid = f
                        sub(/^\/proc\//, "", pid)
                        sub(/\/stat$/, "", pid)
                        printf "%s ", pid
                    }
                }
                close(f)
            }
            exit
        }' /proc/[0-9]*/stat 2>/dev/null`
    fi
    cand_all=""
    for cp in $cand_desc $cand_group; do
        case " $RUN_TESTS_ANCESTORS $RUNNER_SHELL_PID $watchdog_pid $out_pid $err_pid " in
            *" $cp "*) continue ;;
        esac
        cand_all="$cand_all $cp"
    done
    if [ -n "$cand_all" ]; then
        TEST_SURVIVORS=`printf '%s\n' $cand_all | sort -un | tr '\n' ' '`
    fi
    # Check output holders ONLY among our owned candidates (never foreign /proc/*/fd).
    survivor_output_holders=" "
    if [ -n "$TEST_SURVIVORS" ] && [ -n "$test_outputs" ]; then
        for sp in $TEST_SURVIVORS; do
            for sfd in /proc/$sp/fd/*; do
                stgt=`readlink "$sfd" 2>/dev/null` || continue
                case " $test_outputs " in
                    *" $stgt "*)
                        survivor_output_holders="${survivor_output_holders}${sp} "
                        break
                        ;;
                esac
            done
        done
    fi
    # A process in a user namespace of its own that does not hold the test's output is excused (rootless podman pause).
    if [ -n "$TEST_SURVIVORS" ] && survivor_runner_ns=`readlink /proc/$$/ns/user 2>/dev/null` \
        && [ -n "$survivor_runner_ns" ]; then
        survivors_reported=""
        for survivor_pid in $TEST_SURVIVORS; do
            survivor_ns=`readlink /proc/$survivor_pid/ns/user 2>/dev/null`
            case "$survivor_output_holders" in
                *" $survivor_pid "*) survivor_ns="" ;;
            esac
            if [ -z "$survivor_ns" ] || [ "$survivor_ns" = "$survivor_runner_ns" ]; then
                survivors_reported="$survivors_reported$survivor_pid "
            else
                case "$SURVIVORS_NOTED" in
                    *" $1/$survivor_pid "*) ;;
                    *)
                        SURVIVORS_NOTED="$SURVIVORS_NOTED $1/$survivor_pid "
                        survivor_desc=`format_owned_process "$survivor_pid"`
                        echo "note: not ending process $survivor_pid: $survivor_desc: it is in a user namespace of" \
                            "its own and holds no output of the test" >&2
                        ;;
                esac
            fi
        done
        TEST_SURVIVORS=$survivors_reported
    fi
}

print_settings

PASSED_TEST_COUNT=0
FAILED_TEST_COUNT=0
# the tests whose watchdog failed (see run_with_watchdog()), and how many of them passed
WATCHDOG_ERROR_TESTS=""
WATCHDOG_ERROR_COUNT=0
WATCHDOG_ERROR_PASSED_COUNT=0
FLAKY_RETRY_PASSED=""
FLAKY_RETRY_FAILED=""
RETRY_ON_FAILURE=0
RETRY_FAIL_DIR=""
RETRY_ARTIFACT_FILE="${QORE_TEST_RETRY_ARTIFACT:-}"
NEVER_RETRY_PATTERNS_FILE="${QORE_TEST_NEVER_RETRY_FILE:-$BASE_TEST_PATH/runner/never-retry-patterns.txt}"
NEVER_RETRY_PATTERNS=""

# Enable single retry on ordinary test failures in CI jobs that opt in (excluding ThreadSanitizer jobs).
# Also load known-flaky-tests.tsv entries so listed tests keep their issue number in the RETRY line and summary.
FLAKY_RETRY_ENTRIES=""
if [ "${QORE_TEST_RETRY_FLAKY:-0}" = 1 ] && [ -n "${CI_JOB_NAME:-}" ] && [ "$PRINT_TEXT" -eq 1 ]; then
    flaky_platform=""
    flaky_distro=""
    case "$(uname -s)" in
        Darwin) flaky_platform=macos ;;
        Linux)
            flaky_platform=linux
            if [ -f /etc/alpine-release ]; then
                flaky_distro=alpine
            elif grep -qx 'ID=ubuntu' /etc/os-release 2>/dev/null; then
                flaky_distro=ubuntu
            fi
            ;;
    esac
    flaky_arch="$(uname -m)"
    case "$flaky_arch" in
        aarch64) flaky_arch=arm64 ;;
        x86_64) flaky_arch=amd64 ;;
    esac
    flaky_job=$(printf '%s\n' "$CI_JOB_NAME" | sed 's/ [0-9][0-9]*\/[0-9][0-9]*$//')
    case "$flaky_job" in
        test-tsan*|*tsan*) ;;
        *)
            if [ -z "${TSAN_OPTIONS:-}" ]; then
                RETRY_ON_FAILURE=1
                RETRY_FAIL_DIR=`mktemp -d "${TMPDIR:-/tmp}/qore-retry-fails.XXXXXX"` || exit 1
                if [ -r "$NEVER_RETRY_PATTERNS_FILE" ]; then
                    awk '!/^[[:space:]]*($|#)/ { print }' "$NEVER_RETRY_PATTERNS_FILE" \
                        > "$RETRY_FAIL_DIR/.patterns" 2>/dev/null
                    if [ -s "$RETRY_FAIL_DIR/.patterns" ]; then
                        NEVER_RETRY_PATTERNS="$RETRY_FAIL_DIR/.patterns"
                    else
                        rm -f "$RETRY_FAIL_DIR/.patterns"
                    fi
                fi
                flaky_file="${QORE_TEST_FLAKY_FILE:-$BASE_TEST_PATH/runner/known-flaky-tests.tsv}"
                if [ -r "$flaky_file" ]; then
                    FLAKY_RETRY_ENTRIES=$(awk -F '\t' -v job="$flaky_job" \
                        -v platform="$flaky_platform" -v distro="$flaky_distro" -v arch="$flaky_arch" '
                        NF == 3 && $3 ~ /^#[1-9][0-9]*$/ {
                            if ($2 == job) {
                                exact[$1] = $3
                            } else if ($2 != "" && ($2 == platform || $2 == distro || $2 == arch)) {
                                if (!($1 in fallback)) {
                                    fallback[$1] = $3
                                }
                            }
                        }
                        END {
                            for (path in fallback) {
                                if (!(path in exact)) {
                                    exact[path] = fallback[path]
                                }
                            }
                            for (path in exact) {
                                print path, exact[path]
                            }
                        }
                    ' "$flaky_file") || exit 1
                fi
            fi
            ;;
    esac
fi
# Tests can invoke a runner of their own. Its retries must be enabled explicitly.
unset QORE_TEST_RETRY_FLAKY QORE_TEST_FLAKY_FILE QORE_TEST_RETRY_ARTIFACT QORE_TEST_NEVER_RETRY_FILE

QORE_TEST_UNHANDLED=${QORE_TEST_UNHANDLED-report}
case "$QORE_TEST_UNHANDLED" in
    report|fail|off) ;;
    *)
        echo "ERROR: QORE_TEST_UNHANDLED must be report, fail or off" >&2
        exit 1
        ;;
esac
UNHANDLED_KNOWN_FILE="$BASE_TEST_PATH/runner/unhandled-known.tsv"
if [ ! -f "$UNHANDLED_KNOWN_FILE" ]; then
    UNHANDLED_KNOWN_FILE=/dev/null
fi

# What a test leaves in its temporary directory: QORE_TEST_TMP_LEAKS, "report" (the default: a warning), "fail" (the
# test fails; CI sets it) or "off" (or empty: the tests share the run's TMPDIR); each test gets a TMPDIR of its own
# unless it is "off" (see run_test() and check_test_tmpdir(); qore#7817, qore#7823)
case "${QORE_TEST_TMP_LEAKS-report}" in
    report|fail)
        QORE_TEST_TMP_LEAKS=${QORE_TEST_TMP_LEAKS-report}
        ;;
    off|"")
        QORE_TEST_TMP_LEAKS=""
        ;;
    *)
        echo "ERROR: QORE_TEST_TMP_LEAKS is \"report\", \"fail\" or \"off\": '$QORE_TEST_TMP_LEAKS'" >&2
        exit 1
        ;;
esac
# the tests that still leave files in their temporary directory, reported but not failed with "fail": one path from
# the root of the source tree per line (examples/test/runner/test_tmp_leak_known.py checks the list)
TMP_LEAK_KNOWN_FILE="$BASE_TEST_PATH/runner/tmp-leak-known.txt"

# The number of tests run at the same time: QORE_TEST_JOBS, a number or "auto" (the number of CPUs); 1 by default.
# A parallel run prints the output of each test when the test has ended, as a whole.  A test that cannot run beside
# others declares a lane on its own line:
#   # test-parallel: serial - <why>     one serial test at a time, beside the other tests (ex: tests that create
#                                       objects with fixed names in a database schema that has no per-run schema);
#                                       <why> names the shared resource: tests that only share names are a bug
#   # test-parallel: exclusive - <why>  no other test at the same time (ex: tests of the limits of the machine, or of
#                                       timing that the load of other tests changes)
# examples/test/runner/test_parallel_runner.py checks the parallel runner.
case "${QORE_TEST_JOBS:-1}" in
    auto)
        TEST_JOBS=`getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 1`
        ;;
    *[!0-9]*|"")
        echo "ERROR: QORE_TEST_JOBS is a number of tests or \"auto\": '$QORE_TEST_JOBS'" >&2
        exit 1
        ;;
    *)
        TEST_JOBS=${QORE_TEST_JOBS:-1}
        ;;
esac
if [ "$TEST_JOBS" -lt 1 ] 2>/dev/null; then
    TEST_JOBS=1
fi
if [ $MEASURE_TIME -eq 1 ] && [ "$TEST_JOBS" -gt 1 ]; then
    echo "-t measures one test at a time: QORE_TEST_JOBS=$QORE_TEST_JOBS is ignored"
    TEST_JOBS=1
fi
if [ "$TEST_JOBS" -gt "$TEST_COUNT" ]; then
    TEST_JOBS=$TEST_COUNT
fi

# Run single test with timeout (default 300s = 5 minutes).
# A test that legitimately needs more time than the default declares its own budget with a
# "# test-timeout: <seconds>" comment on its own line; the default still guards every other test, so a
# test that hangs is still reported quickly.
# Use gtimeout on macOS (GNU coreutils), timeout on Linux.
TEST_TIMEOUT=${TEST_TIMEOUT:-300}
# (TIMEOUT_CMD is set above, before the build is checked)

# GNU timeout aborts a test that exceeds its time limit, so the test dumps core and the stacks of its threads
# show where it hangs; BusyBox timeout (Alpine) keeps SIGTERM, as the exit code of an abort there would be
# taken for a crash
TIMEOUT_SIGNAL_OPTS=""
if [ -n "$TIMEOUT_CMD" ] && $TIMEOUT_CMD --version 2>/dev/null | grep -q GNU; then
    TIMEOUT_SIGNAL_OPTS="-s ABRT -k 60"
fi

# The files of this runner, removed by their exact names when it ends
TEST_START_MARKER=""
TEST_CORES_BEFORE=""
TEST_EVENT_DIR=""
TEST_EVENT_FIFO=""
TEST_TMPDIR=""
TEST_STRICT_CTYPE_SO=""
remove_runner_files() {
    for f in "$TEST_START_MARKER" "$TEST_CORES_BEFORE" "$TEST_EVENT_FIFO" "$TEST_STRICT_CTYPE_SO"; do
        if [ -n "$f" ]; then
            rm -f "$f"
        fi
    done
    # the temporary directory of a test that an interrupted run did not get to check (see run_test())
    if [ -n "$TEST_TMPDIR" ]; then
        remove_test_tmpdir "$TEST_TMPDIR"
    fi
    if [ -n "$TEST_EVENT_DIR" ]; then
        rm -f "$TEST_EVENT_DIR/unhandled" "$TEST_EVENT_DIR/summary" "$TEST_EVENT_DIR/stdout" "$TEST_EVENT_DIR/stderr" \
            "$TEST_EVENT_DIR/out" "$TEST_EVENT_DIR/err" "$TEST_EVENT_DIR/test-pid" "$TEST_EVENT_DIR/test-pid.tmp" \
            "$TEST_EVENT_DIR/survivors" "$TEST_EVENT_DIR/survivors.tmp" "$TEST_EVENT_DIR/excused" \
            "$TEST_EVENT_DIR/excused.tmp" "$TEST_EVENT_DIR/helper-done" "$TEST_EVENT_DIR/helper-done.tmp" \
            "$TEST_EVENT_DIR/timed-out"
        rmdir "$TEST_EVENT_DIR" 2>/dev/null
    fi
    if [ -n "$RETRY_FAIL_DIR" ]; then
        rm -rf "$RETRY_FAIL_DIR"
        RETRY_FAIL_DIR=""
    fi
}
trap remove_runner_files 0
# The test that runs and its watchdog (see run_with_watchdog()), while one runs; *_starting is 1 from just before the
# process is started until its ID is recorded, so that the trap below takes it from $! in that window if $! has
# changed since the flag was set (*_before_pid, $! then: the previous test's watchdog, for example)
test_pid=""
test_starting=0
# the process group of the test (the real test PID when running under the helper, or test_pid in fallback mode)
test_group=""
test_before_pid=""
watchdog_pid=""
watchdog_starting=0
watchdog_before_pid=""

# Per-test helper script (python3 -I -S): isolates one test per invocation without reading foreign /proc/*/environ or
# running ps -E.  On Linux sets PR_SET_CHILD_SUBREAPER and PR_SET_PDEATHSIG; on macOS watches the runner shell with
# kqueue NOTE_EXIT.  The helper starts the test as the leader of a process group of its own, writes the real test PID
# to _QORE_HELPER_PID_FILE before exec, closes all inherited descriptors, forwards HUP/INT/TERM to the test's group,
# reaps adopted children continuously, and when the test ends lists/kills/reaps all remaining non-excused descendants
# before exiting with the test's exact exit status or signal (with RLIMIT_CORE=0 in itself only).
TEST_HELPER_SCRIPT='
import errno, os, resource, signal, subprocess, sys, time

IS_LINUX = os.path.isdir("/proc/self")
IS_MACOS = (sys.platform == "darwin")
if IS_LINUX:
    import ctypes
    _libc = ctypes.CDLL(None, use_errno=True)
    _libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    _libc.prctl.restype = ctypes.c_int
    PR_SET_PDEATHSIG = 1
    PR_SET_DUMPABLE = 4
    PR_SET_CHILD_SUBREAPER = 36
elif IS_MACOS:
    import select

pid_file = os.environ.pop("_QORE_HELPER_PID_FILE", "")
surv_file = os.environ.pop("_QORE_HELPER_SURV_FILE", "")
exc_file = os.environ.pop("_QORE_HELPER_EXC_FILE", "")
done_file = os.environ.pop("_QORE_HELPER_DONE_FILE", "")
timed_out_file = os.environ.pop("_QORE_HELPER_TIMED_OUT_FILE", "")
test_path = os.environ.pop("_QORE_HELPER_TEST_PATH", "")
outputs_raw = os.environ.pop("_QORE_HELPER_OUTPUTS", "")
lc_ctype_set = os.environ.pop("_QORE_HELPER_LC_CTYPE_SET", "")
lc_ctype_orig = os.environ.pop("_QORE_HELPER_LC_CTYPE", "")
test_outputs = set(outputs_raw.split()) if outputs_raw else set()

argv = sys.argv[1:]
if not argv:
    os._exit(127)

shell_pid = os.getppid()
if IS_LINUX:
    if _libc.prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0:
        os._exit(125)
    _libc.prctl(PR_SET_PDEATHSIG, signal.SIGTERM, 0, 0, 0)
    if os.getppid() != shell_pid:
        os._exit(143)

fwd_sigs = {signal.SIGHUP, signal.SIGINT, signal.SIGTERM}
orig_mask = signal.pthread_sigmask(signal.SIG_BLOCK, fwd_sigs)
go_r, go_w = os.pipe()
helper_pid = os.getpid()

child_pid = os.fork()
if child_pid == 0:
    os.close(go_w)
    try:
        os.setpgid(0, 0)
    except OSError:
        pass
    try:
        os.read(go_r, 1)
    except OSError:
        pass
    os.close(go_r)
    if IS_LINUX:
        _libc.prctl(PR_SET_PDEATHSIG, signal.SIGKILL, 0, 0, 0)
        if os.getppid() != helper_pid:
            os._exit(137)
    os.environ["QORE_TEST_SIGNAL_PARENT"] = str(helper_pid)
    # Restore LC_CTYPE to pre-Python state (PEP 538 coerces C/POSIX locales in Python startup).
    if lc_ctype_set == "1":
        os.environ["LC_CTYPE"] = lc_ctype_orig
    elif lc_ctype_set == "0":
        os.environ.pop("LC_CTYPE", None)
    # Restore Python-ignored signals to SIG_DFL so the test inherits default dispositions.
    for _sig_name in ("SIGPIPE", "SIGXFSZ"):
        _s = getattr(signal, _sig_name, None)
        if _s is not None:
            try:
                signal.signal(_s, signal.SIG_DFL)
            except OSError:
                pass
    signal.pthread_sigmask(signal.SIG_SETMASK, orig_mask)
    try:
        os.execvp(argv[0], argv)
    except OSError as e:
        try:
            os.write(2, ("run_tests.sh: exec %s: %s\n" % (argv[0], e.strerror or e)).encode("utf-8", "replace"))
        except OSError:
            pass
        os._exit(127 if e.errno == errno.ENOENT else 126)

os.close(go_r)
try:
    os.setpgid(child_pid, child_pid)
except OSError:
    pass
try:
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
except OSError:
    pass
if IS_LINUX:
    # Prevent a piped core_pattern from writing a second core when the helper repeats the child signal.
    _libc.prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)

def write_atomic(path, text):
    if not path:
        return
    tmp = path + ".tmp"
    try:
        with open(tmp, "w") as f:
            f.write(text)
        os.replace(tmp, path)
    except OSError:
        pass

kq = None
kq_child_ok = False
if IS_MACOS:
    # Register NOTE_EXIT before releasing the child so child_pid cannot exit before registration,
    # allowing us to keep child_pid as an unreaped zombie throughout cleanup.
    kq = select.kqueue()
    try:
        kq.control([select.kevent(child_pid, filter=select.KQ_FILTER_PROC,
                                  flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                                  fflags=select.KQ_NOTE_EXIT)], 0, 0)
        kq_child_ok = True
    except OSError:
        kq_child_ok = False
    try:
        kq.control([select.kevent(shell_pid, filter=select.KQ_FILTER_PROC,
                                  flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                                  fflags=select.KQ_NOTE_EXIT)], 0, 0)
    except OSError:
        pass

write_atomic(pid_file, "%d\n" % child_pid)
os.close(go_w)

# H6: close all inherited descriptors so output pipes, capture FIFOs and pass_fds are never held by the helper.
devnull = os.open(os.devnull, os.O_RDWR)
for _fd in (0, 1, 2):
    try:
        os.dup2(devnull, _fd)
    except OSError:
        pass
if devnull > 2:
    os.close(devnull)
_keep_fds = {0, 1, 2}
if kq is not None:
    _keep_fds.add(kq.fileno())
_fd_dir = "/proc/self/fd" if IS_LINUX else ("/dev/fd" if os.path.isdir("/dev/fd") else "")
if _fd_dir:
    try:
        _open_fds = [int(x) for x in os.listdir(_fd_dir) if x.isdigit() and int(x) >= 3]
    except OSError:
        _open_fds = list(range(3, 1024))
    for _fd in _open_fds:
        if _fd in _keep_fds:
            continue
        try:
            os.close(_fd)
        except OSError:
            pass
else:
    for _fd in range(3, 1024):
        if _fd in _keep_fds:
            continue
        try:
            os.close(_fd)
        except OSError:
            pass

child_reaped = False

def kill_group(sig):
    if child_reaped:
        return
    # child_pid is kept unreaped until cleanup finishes, so its PGID cannot be reused.
    try:
        os.killpg(child_pid, sig)
    except OSError:
        try:
            os.kill(child_pid, sig)
        except OSError:
            pass

forwarded_sig = [0]
parent_died = [False]

def on_signal(signum, _frame):
    if IS_LINUX and os.getppid() != shell_pid:
        parent_died[0] = True
        kill_group(signal.SIGTERM)
    else:
        forwarded_sig[0] = signum
        kill_group(signum)

for _s in fwd_sigs:
    try:
        signal.signal(_s, on_signal)
    except OSError:
        pass
signal.pthread_sigmask(signal.SIG_UNBLOCK, fwd_sigs)

if os.getppid() != shell_pid:
    parent_died[0] = True
    kill_group(signal.SIGTERM)

child_status = None
child_exited = False
if IS_LINUX:
    parent_kill_deadline = None
    while not child_exited:
        if parent_died[0]:
            if parent_kill_deadline is None:
                parent_kill_deadline = time.monotonic() + 0.5
                kill_group(signal.SIGTERM)
            try:
                si = os.waitid(os.P_ALL, 0, os.WEXITED | os.WNOWAIT | os.WNOHANG)
            except ChildProcessError:
                break
            if si is None:
                if time.monotonic() >= parent_kill_deadline:
                    kill_group(signal.SIGKILL)
                    parent_kill_deadline = time.monotonic() + 0.5
                time.sleep(0.02)
                continue
            if si.si_pid == child_pid:
                child_exited = True
                break
            try:
                os.waitpid(si.si_pid, os.WNOHANG)
            except ChildProcessError:
                pass
            continue
        try:
            si = os.waitid(os.P_ALL, 0, os.WEXITED | os.WNOWAIT)
        except InterruptedError:
            continue
        except ChildProcessError:
            break
        if si is None:
            continue
        if si.si_pid == child_pid:
            # Keep child_pid as a zombie until all descendants and its group are cleaned up.
            child_exited = True
            break
        try:
            os.waitpid(si.si_pid, os.WNOHANG)
        except ChildProcessError:
            pass
elif IS_MACOS and kq is not None and kq_child_ok:
    if os.getppid() != shell_pid:
        parent_died[0] = True
        kill_group(signal.SIGTERM)
    parent_kill_deadline = None
    while not child_exited:
        timeout = None
        if parent_died[0]:
            if parent_kill_deadline is None:
                parent_kill_deadline = time.monotonic() + 0.5
            rem = parent_kill_deadline - time.monotonic()
            if rem <= 0:
                kill_group(signal.SIGKILL)
                parent_kill_deadline = time.monotonic() + 0.5
                rem = 0.05
            timeout = max(0.01, rem)
        try:
            evs = kq.control(None, 2, timeout)
        except InterruptedError:
            continue
        except OSError:
            break
        for ev in evs:
            if ev.ident == shell_pid:
                parent_died[0] = True
                kill_group(signal.SIGTERM)
            elif ev.ident == child_pid:
                # Keep child_pid as a zombie until cleanup finishes.
                child_exited = True
                break
    kq.close()
    kq = None
else:
    if kq is not None:
        kq.close()
        kq = None
    if hasattr(os, "waitid") and hasattr(os, "WNOWAIT"):
        while not child_exited:
            try:
                si = os.waitid(os.P_PID, child_pid, os.WEXITED | os.WNOWAIT)
            except InterruptedError:
                continue
            except ChildProcessError:
                break
            if si is not None and si.si_pid == child_pid:
                child_exited = True
                break
    else:
        # Fallback (only when kqueue registration fails and Python lacks waitid): a narrow window remains between
        # os.waitpid() returning and child_reaped = True, and the cleanup scan below searches by the child PGID
        # after the reap; accepted because PID/PGID reuse within that window is remote on this rare branch.
        while child_status is None:
            try:
                p, st = os.waitpid(child_pid, 0)
                if p == child_pid:
                    child_status = st
                    child_exited = True
                    child_reaped = True
            except InterruptedError:
                continue
            except ChildProcessError:
                child_reaped = True
                break

def reap_other_children(pids):
    for p in pids:
        if p == child_pid:
            continue
        try:
            os.waitpid(p, os.WNOHANG)
        except ChildProcessError:
            pass

def qore_script_basename(pid):
    try:
        with open("/proc/%d/cmdline" % pid, "rb") as f:
            parts = [x.decode("utf-8", "replace") for x in f.read().split(b"\0") if x]
    except OSError:
        return ""
    first = ""
    for arg in parts[1:]:
        if arg.startswith("-"):
            continue
        base = os.path.basename(arg)
        if arg.endswith((".qtest", ".q", ".qr")):
            return base
        if not first:
            first = base
    return first

def read_proc_stat(pid):
    try:
        with open("/proc/%d/stat" % pid, "rb") as f:
            raw = f.read()
    except OSError:
        return None
    lpar = raw.find(b"(")
    rpar = raw.rfind(b")")
    if lpar < 0 or rpar <= lpar:
        return None
    comm = raw[lpar + 1:rpar].decode("utf-8", "replace")
    fields = raw[rpar + 2:].decode("ascii", "replace").split()
    if len(fields) < 20:
        return None
    try:
        return (comm, fields[0], int(fields[1]), int(fields[2]), int(fields[6]), int(fields[19]))
    except ValueError:
        return None

def scan_owned():
    to_kill = {}
    watchers = []
    excused = {}
    other_zombies = []
    if IS_LINUX:
        stats = {}
        children = {}
        try:
            entries = os.listdir("/proc")
        except OSError:
            entries = []
        for entry in entries:
            if not entry.isdigit():
                continue
            pid = int(entry)
            info = read_proc_stat(pid)
            if not info:
                continue
            stats[pid] = info
            children.setdefault(info[2], []).append(pid)
        owned = set()
        queue = [helper_pid]
        while queue:
            cur = queue.pop()
            for ch in children.get(cur, ()):
                if ch not in owned:
                    owned.add(ch)
                    queue.append(ch)
        for pid, info in stats.items():
            if info[3] == child_pid:
                owned.add(pid)
        owned.discard(helper_pid)
        owned.discard(child_pid)
        try:
            self_ns = os.readlink("/proc/self/ns/user")
        except OSError:
            self_ns = ""
        try:
            with open("/proc/uptime", "r", errors="replace") as f:
                uptime = float(f.read().split()[0])
        except (OSError, ValueError, IndexError):
            uptime = 0.0
        try:
            hz = os.sysconf("SC_CLK_TCK")
        except (OSError, ValueError):
            hz = 100
        for pid in sorted(owned):
            info = stats.get(pid)
            if not info:
                continue
            comm, state, ppid, pgid, flags, starttime = info
            if state in ("Z", "X", "x") or (flags & 4):
                if ppid == helper_pid and state in ("Z", "X", "x"):
                    other_zombies.append(pid)
                continue
            # Check output holders ONLY among our own descendants.
            holds_out = False
            if test_outputs:
                try:
                    for fd_name in os.listdir("/proc/%d/fd" % pid):
                        try:
                            tgt = os.readlink("/proc/%d/fd/%s" % (pid, fd_name))
                        except OSError:
                            continue
                        if tgt in test_outputs:
                            holds_out = True
                            break
                except OSError:
                    pass
            try:
                p_ns = os.readlink("/proc/%d/ns/user" % pid)
            except OSError:
                p_ns = ""
            age = max(0, int(uptime - starttime / float(hz))) if uptime else 0
            label = comm
            if comm == "qore":
                sb = qore_script_basename(pid)
                if sb:
                    label = "qore (%s)" % sb
            desc = "pid %d (ppid %d, age %ds, comm %s, test %s)" % (pid, ppid, age, label, test_path or "?")
            if not holds_out and self_ns and p_ns and p_ns != self_ns:
                excused[pid] = "note: not ending process %d: %s: it is in a user namespace of its own and holds no output of the test\n" % (pid, desc)
                continue
            # BusyBox timeout watcher exemption (qore_ci_running_processes)
            try:
                exe = os.readlink("/proc/%d/exe" % pid)
            except OSError:
                exe = ""
            if not exe and comm == "timeout":
                # A BusyBox timeout watcher can begin exiting between the initial /proc scan and
                # readlink(/proc/<pid>/exe), making exe unreadable while the earlier stat snapshot still
                # showed it alive; look at exe and stat once more before counting it.
                try:
                    exe = os.readlink("/proc/%d/exe" % pid)
                except OSError:
                    exe = ""
                re_info = read_proc_stat(pid)
                if not re_info or re_info[5] != starttime:
                    continue
                re_comm, re_state, re_ppid, _, re_flags, _ = re_info
                if re_state in ("Z", "X", "x") or (re_flags & 4):
                    if re_ppid == helper_pid and re_state in ("Z", "X", "x"):
                        other_zombies.append(pid)
                    continue
                comm = re_comm
            if exe.endswith("/busybox"):
                is_watcher = (comm == "timeout")
                if not is_watcher:
                    try:
                        with open("/proc/%d/cmdline" % pid, "rb") as f:
                            arg0 = f.read().split(b"\0", 1)[0].decode("utf-8", "replace")
                        if os.path.basename(arg0) == "timeout":
                            is_watcher = True
                    except OSError:
                        pass
                if is_watcher:
                    watchers.append(pid)
                    continue
            to_kill[pid] = "  %s\n" % desc
    else:
        # macOS / non-proc: group and parent chain only, never ps -E or command=
        ps_pid = -1
        proc = None
        try:
            proc = subprocess.Popen(["ps", "-A", "-o", "pid=,ppid=,pgid=,stat=,etime=,comm="],
                                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors="replace")
            ps_pid = proc.pid
            out, _ = proc.communicate(timeout=5)
            lines = out.splitlines() if proc.returncode == 0 else []
        except (OSError, subprocess.TimeoutExpired):
            if proc is not None:
                try:
                    proc.kill()
                    proc.wait()
                except OSError:
                    pass
            lines = []
        stats = {}
        children = {}
        for line in lines:
            parts = line.split(None, 5)
            if len(parts) < 6:
                continue
            try:
                pid, ppid, pgid = int(parts[0]), int(parts[1]), int(parts[2])
            except ValueError:
                continue
            state, etime, comm = parts[3], parts[4], os.path.basename(parts[5].strip())
            stats[pid] = (comm, state, ppid, pgid, etime)
            children.setdefault(ppid, []).append(pid)
        owned = set()
        queue = [helper_pid]
        while queue:
            cur = queue.pop()
            for ch in children.get(cur, ()):
                if ch not in owned:
                    owned.add(ch)
                    queue.append(ch)
        for pid, info in stats.items():
            if info[3] == child_pid:
                owned.add(pid)
        owned.discard(helper_pid)
        owned.discard(child_pid)
        owned.discard(ps_pid)
        for pid in sorted(owned):
            comm, state, ppid, pgid, etime = stats[pid]
            if state.startswith(("Z", "X", "x")):
                continue
            to_kill[pid] = "  pid %d (ppid %d, age %s, comm %s, test %s)\n" % (pid, ppid, etime, comm, test_path or "?")
    return to_kill, watchers, excused, other_zombies

timed_out = bool(timed_out_file and os.path.exists(timed_out_file))
suppress_report = bool(forwarded_sig[0] or parent_died[0] or timed_out)
if suppress_report:
    kill_group(signal.SIGKILL)

reported = {}
excused_all = {}
cleanup_exhausted = False
remaining_pids = []
for _round in range(200):
    to_kill, watchers, new_exc, other_zombies = scan_owned()
    reap_other_children(other_zombies)
    for _p, _line in new_exc.items():
        if _p not in excused_all:
            excused_all[_p] = _line
    if not suppress_report:
        for _p, _line in to_kill.items():
            if _p not in reported:
                reported[_p] = _line
    kill_pids = list(to_kill.keys()) + watchers
    if not kill_pids:
        break
    kill_group(signal.SIGKILL)
    for _p in kill_pids:
        try:
            os.kill(_p, signal.SIGKILL)
        except OSError:
            pass
    reap_other_children(kill_pids)
    time.sleep(0.01)
else:
    to_kill, watchers, _, other_zombies = scan_owned()
    reap_other_children(other_zombies)
    remaining_pids = sorted(list(to_kill.keys()) + watchers)
    if remaining_pids:
        cleanup_exhausted = True

# One last reap of any adopted non-test zombies before finally reaping child_pid.
_, _, _, _final_zombies = scan_owned()
reap_other_children(_final_zombies)

# Block forwarded signals before reaping child_pid so on_signal() cannot signal its PGID after it is reaped.
# (The re-raise path below unblocks the single signal needed to repeat the fatal signal of the child.)
try:
    signal.pthread_sigmask(signal.SIG_BLOCK, fwd_sigs)
except OSError:
    pass
child_reaped = True

# Reap child_pid LAST so its PID and process group could never be reused during cleanup.
if child_status is None:
    try:
        _, child_status = os.waitpid(child_pid, 0)
    except ChildProcessError:
        pass

if excused_all:
    write_atomic(exc_file, "".join(excused_all[p] for p in sorted(excused_all)))
surv_lines = []
if reported and not suppress_report:
    surv_lines.extend(reported[p] for p in sorted(reported))
if cleanup_exhausted:
    surv_lines.append("  *** cleanup round limit (200) reached with processes still alive: %s ***\n"
                      % ", ".join(str(p) for p in remaining_pids))
if surv_lines:
    write_atomic(surv_file, "".join(surv_lines))
write_atomic(done_file, "ok\n")

if cleanup_exhausted:
    os._exit(1)
if child_status is None:
    os._exit(1)
if os.WIFEXITED(child_status):
    os._exit(os.WEXITSTATUS(child_status))
if os.WIFSIGNALED(child_status):
    sig = os.WTERMSIG(child_status)
    try:
        signal.signal(sig, signal.SIG_DFL)
        signal.pthread_sigmask(signal.SIG_UNBLOCK, {sig})
        os.kill(os.getpid(), sig)
    except OSError:
        pass
    os._exit(128 + sig)
os._exit(1)
'

# Probe the per-test subreaper/kqueue helper (python3 -I -S).  Falls back to perl/setsid with a one-line notice.
TEST_HELPER_TOOL=""
TEST_GROUP_TOOL=""
if [ -r /proc/self/stat ]; then
    if command -v python3 > /dev/null 2>&1 && python3 -I -S -c '
import ctypes, sys
libc = ctypes.CDLL(None, use_errno=True)
libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
libc.prctl.restype = ctypes.c_int
sys.exit(0 if libc.prctl(36, 1, 0, 0, 0) == 0 else 1)
' > /dev/null 2>&1; then
        TEST_HELPER_TOOL=python3
        TEST_GROUP_TOOL=helper
    fi
elif [ "`uname -s 2>/dev/null`" = Darwin ]; then
    if command -v python3 > /dev/null 2>&1 && python3 -I -S -c 'import select; select.kqueue().close()' > /dev/null 2>&1; then
        TEST_HELPER_TOOL=python3
        TEST_GROUP_TOOL=helper
    fi
fi
if [ -z "$TEST_HELPER_TOOL" ]; then
    if command -v perl > /dev/null 2>&1 && perl -e 'exit 0' > /dev/null 2>&1; then
        TEST_GROUP_TOOL=perl
    elif command -v setsid > /dev/null 2>&1; then
        TEST_GROUP_TOOL=setsid
    fi
    if [ "${LIST_TESTS:-0}" -eq 0 ] && { [ -r /proc/self/stat ] || [ "`uname -s 2>/dev/null`" = Darwin ]; }; then
        echo "*** NOTE: per-test subreaper helper unavailable (python3 or prctl missing); escaped process detection is weaker ***" >&2
    fi
elif [ "${MEASURE_TIME:-0}" -eq 1 ] && [ "${LIST_TESTS:-0}" -eq 0 ]; then
    echo "*** NOTE: timed runs (-t) do not use the per-test subreaper helper; escaped process detection is weaker ***" >&2
fi

# Prints the real test PID (written by the per-test helper to TEST_EVENT_DIR/test-pid), or the fallback PID given.
resolve_real_test_pid() {
    if [ "$TEST_HELPER_TOOL" = python3 ] && [ -n "$TEST_EVENT_DIR" ] && [ -r "$TEST_EVENT_DIR/test-pid" ]; then
        rt_pid=""
        read -r rt_pid < "$TEST_EVENT_DIR/test-pid" 2>/dev/null
        case "$rt_pid" in
            ''|*[!0-9]*) ;;
            *) echo "$rt_pid"; return 0 ;;
        esac
    fi
    echo "$1"
}

# Replaces the shell with the per-test helper (or perl/setsid fallback), running the test as the leader of a process
# group of its own.
exec_in_test_group() {
    if [ "$TEST_HELPER_TOOL" = python3 ]; then
        if [ -n "$TEST_EVENT_DIR" ]; then
            rm -f "$TEST_EVENT_DIR/helper-done" "$TEST_EVENT_DIR/helper-done.tmp" \
                "$TEST_EVENT_DIR/survivors" "$TEST_EVENT_DIR/survivors.tmp" \
                "$TEST_EVENT_DIR/excused" "$TEST_EVENT_DIR/excused.tmp" \
                "$TEST_EVENT_DIR/test-pid" "$TEST_EVENT_DIR/test-pid.tmp" \
                "$TEST_EVENT_DIR/timed-out"
        fi
        _QORE_HELPER_PID_FILE="${TEST_EVENT_DIR:+$TEST_EVENT_DIR/test-pid}"
        _QORE_HELPER_SURV_FILE="${TEST_EVENT_DIR:+$TEST_EVENT_DIR/survivors}"
        _QORE_HELPER_EXC_FILE="${TEST_EVENT_DIR:+$TEST_EVENT_DIR/excused}"
        _QORE_HELPER_DONE_FILE="${TEST_EVENT_DIR:+$TEST_EVENT_DIR/helper-done}"
        _QORE_HELPER_TIMED_OUT_FILE="${TEST_EVENT_DIR:+$TEST_EVENT_DIR/timed-out}"
        _QORE_HELPER_TEST_PATH="$test"
        if [ "${LC_CTYPE+set}" = set ]; then
            _QORE_HELPER_LC_CTYPE_SET=1
            _QORE_HELPER_LC_CTYPE="$LC_CTYPE"
        else
            _QORE_HELPER_LC_CTYPE_SET=0
            _QORE_HELPER_LC_CTYPE=""
        fi
        if [ -n "$TEST_LOG" ]; then
            _QORE_HELPER_OUTPUTS="$TEST_LOG"
        else
            _QORE_HELPER_OUTPUTS="$TEST_OUTPUT_PIPES"
        fi
        export _QORE_HELPER_PID_FILE _QORE_HELPER_SURV_FILE _QORE_HELPER_EXC_FILE _QORE_HELPER_DONE_FILE \
            _QORE_HELPER_TIMED_OUT_FILE _QORE_HELPER_TEST_PATH _QORE_HELPER_OUTPUTS \
            _QORE_HELPER_LC_CTYPE_SET _QORE_HELPER_LC_CTYPE
        exec python3 -I -S -c "$TEST_HELPER_SCRIPT" "$@"
    fi
    case "$TEST_GROUP_TOOL" in
        perl)
            # a group that cannot be made is no reason not to run the test: it runs in the runner's group then
            exec perl -e 'setpgrp(0, 0) or warn "run_tests.sh: the test runs without a process group of its own:" .
                    " setpgrp: $!\n";
                exec { $ARGV[0] } @ARGV or die "exec $ARGV[0]: $!\n"' -- "$@"
            ;;
        setsid) exec setsid "$@" ;;
    esac
    exec "$@"
}

# The shell that starts the tests (this runner, or the shell that runs a test of a parallel run; see
# run_tests_parallel()): the parent of each test's helper/process
RUNNER_SHELL_PID=$$

# Returns 0 if the given process is a child of the given parent (RUNNER_SHELL_PID by default) that has not been reaped.
test_is_shell_child() {
    child_expected=${2:-$RUNNER_SHELL_PID}
    child_parent=""
    if [ -r /proc/self/stat ]; then
        child_stat=""
        { IFS= read -r child_stat < /proc/$1/stat; } 2>/dev/null
        # the fields after the command name, which is in parentheses and may contain either: the state, the parent
        child_stat=${child_stat##*) }
        child_parent=${child_stat#* }
        child_parent=${child_parent%% *}
    else
        child_parent=`ps -o ppid= -p $1 2>/dev/null`
    fi
    [ -n "$child_parent" ] && [ $child_parent -eq $child_expected ] 2>/dev/null
}

# Sends the given signal to the test (via its helper when active, or its process group in fallback mode).
signal_test_group() {
    if ! test_is_shell_child $2; then
        return
    fi
    if [ "$TEST_HELPER_TOOL" = python3 ]; then
        if [ "$1" = KILL ]; then
            sig_real_pid=`resolve_real_test_pid ""`
            if [ -n "$sig_real_pid" ] && test_is_shell_child "$sig_real_pid" "$2"; then
                kill -KILL -$sig_real_pid 2>/dev/null
                kill -KILL $sig_real_pid 2>/dev/null
            fi
            # let the helper reap the killed test and finish cleaning up any adopted orphans
            sig_wait=0
            while [ $sig_wait -lt 20 ] && test_is_shell_child $2 && kill -0 $2 2>/dev/null; do
                sleep 0.05
                sig_wait=$((sig_wait + 1))
            done
            if test_is_shell_child $2; then
                kill -KILL $2 2>/dev/null
            fi
        else
            kill -$1 $2 2>/dev/null
        fi
        return
    fi
    if [ -n "$TEST_GROUP_TOOL" ] && kill -0 -$2 2>/dev/null; then
        kill -$1 -$2 2>/dev/null
    else
        kill -$1 $2 2>/dev/null
    fi
}

# Kills what is left of the process group of the test whose process is given, once that process has ended and has been
# waited for (see exec_in_test_group()).
end_test_group() {
    if [ -n "$TEST_GROUP_TOOL" ] && [ -n "$1" ]; then
        kill -KILL -$1 2>/dev/null
    fi
}

# Prints any excused user-namespace notes recorded by the per-test helper (once per process).
print_helper_excused() {
    if [ -n "$TEST_EVENT_DIR" ] && [ -s "$TEST_EVENT_DIR/excused" ]; then
        while IFS= read -r exc_line; do
            exc_pid=`printf '%s\n' "$exc_line" | sed -n 's/^note: not ending process \([0-9][0-9]*\):.*/\1/p'`
            case "$SURVIVORS_NOTED" in
                *" $TEST_PROCESS_MARK/$exc_pid "*) continue ;;
            esac
            SURVIVORS_NOTED="$SURVIVORS_NOTED $TEST_PROCESS_MARK/$exc_pid "
            printf '%s\n' "$exc_line" >&2
        done < "$TEST_EVENT_DIR/excused"
        rm -f "$TEST_EVENT_DIR/excused"
    fi
}

# Ends the processes the current test left (fallback mode; when helper is active it kills and reaps them before exiting)
end_test_survivors() {
    print_helper_excused
    if [ "$TEST_HELPER_TOOL" = python3 ]; then
        return
    fi
    if [ -z "$TEST_PROCESS_MARK" ]; then
        return
    fi
    find_test_survivors "$TEST_PROCESS_MARK"
    if [ -z "$TEST_SURVIVORS" ]; then
        return
    fi
    runner_survivors=""
    while read -r kind pid cmd; do
        case "$kind" in
            watcher|running)
                if [ "$pid" != "$1" ]; then
                    runner_survivors="$runner_survivors $pid"
                fi
                ;;
        esac
    done <<EOF
`qore_ci_running_processes $TEST_SURVIVORS`
EOF
    if [ -n "$runner_survivors" ]; then
        kill -KILL $runner_survivors 2>/dev/null
    fi
}
# Ends the runner for a signal (the name and the number): a shell does not run its EXIT trap when a signal ends it, so
# this does what the end of a run does, in this order:
# - the watchdog of the test that runs is stopped ("exit" on its FIFO, which ends it in every phase without ending
#   the test, and ends its FIFO reader, which GNU timeout runs in a process group of its own, where a SIGHUP from a
#   terminal does not reach it): left running, it would end a process minutes later that may have reused the test's
#   process ID;
# - the processes the test left are ended at once (a CI executor may end the job soon after the signal);
# - the test is sent the signal (SIGTERM for SIGINT, which a command that a non-interactive shell runs in the
#   background ignores, so that a SIGINT from a terminal does not reach it either) and waited for, for at most
#   TEST_INTERRUPT_WAIT seconds: a helper waits that long for the trap to report that the test has ended, and sends
#   it SIGKILL if it has not (a test that handles the signal and hangs);
# - what the test left meanwhile is ended, and the files are removed;
# - the runner ends by the signal itself, so that its caller (a loop in bash, for example) sees why.
# A test that runs in the foreground (without the watchdog) is waited for before a trap runs, as a shell defers traps
# until its foreground command has ended.
# The shell that runs a test of a parallel run (a third argument, "job"; see run_tests_parallel()) ends its test in
# the same way, and then exits with 128 plus the number of the signal: its files are the runner's, which removes them,
# and $$ there is the runner, which is not signalled again.
runner_signaled() {
    # a second signal while the trap runs is ignored: re-entered, the trap would start a second helper and lose the
    # first one, which would hold the output and act on a test long gone; re-raising the signal below resets it
    trap '' HUP INT TERM
    # the words are split as usual: a trap that interrupts "IFS= read" runs with that IFS in bash
    unset IFS
    if [ -z "$test_pid" ] && [ $test_starting -eq 1 ] && [ "$!" != "$test_before_pid" ]; then
        test_pid=$!
    fi
    if [ -z "$watchdog_pid" ] && [ $watchdog_starting -eq 1 ] && [ "$!" != "$watchdog_before_pid" ]; then
        watchdog_pid=$!
    fi
    if [ -n "$watchdog_pid" ]; then
        echo exit >&4 2>/dev/null
        wait $watchdog_pid 2>/dev/null
        watchdog_pid=""
    fi
    end_test_survivors "$test_pid"
    # the group of a test that has ended and been waited for, whose processes were not ended yet; when the per-test
    # helper ran, it already ended the test's group before reaping the test process, so do not signal test_group
    # afterwards (without the helper, keep the existing group kill).  If the helper died before writing helper-done
    # after the test had started (test-pid is non-empty), report it as the normal path does; do not signal test_group
    # or claim end_test_survivors can find children reparented above the runner shell.
    if [ -z "$test_pid" ] && [ -n "$test_group" ]; then
        if [ "$TEST_HELPER_TOOL" != python3 ]; then
            end_test_group $test_group
        elif [ $PLAIN_TIMEOUT -eq 0 ] && [ $MEASURE_TIME -eq 0 ] && [ -n "$TIMEOUT_CMD" ] \
                && [ -n "$TEST_EVENT_DIR" ] && [ -s "$TEST_EVENT_DIR/test-pid" ] \
                && [ ! -s "$TEST_EVENT_DIR/helper-done" ]; then
            echo "*** FAILURE: the per-test helper did not finish cleanup (it was killed or aborted); processes the test started may still be running ***"
        fi
        test_group=""
    fi
    if [ -n "$test_pid" ]; then
        # the signal goes to every process of the test (see exec_in_test_group())
        if [ "$1" = INT ]; then
            signal_test_group TERM $test_pid
        else
            signal_test_group $1 $test_pid
        fi
        # the helper reads the trap's report that the test has ended from a FIFO of the runner's own, for at most
        # TEST_INTERRUPT_WAIT seconds, and then kills the test, but only a process that still has the test's
        # QORE_TEST_PROCESS_MARK (see test_has_mark()): if the test ended and was waited for just before, its process
        # ID may belong to another process by then, which has not.  The FIFO is open for reading and writing here, so
        # that neither side blocks.  The helper kills the test itself rather than signalling the runner to do it: a
        # trapped signal runs another trap inside this one while it waits (dash runs a second TERM's trap there), so
        # the runner's kill would have to be safe in a nested trap; the mark check makes the helper's kill safe
        # instead.  If the helper cannot be started, the test is killed at once (once its mark is confirmed), so the
        # wait below is always bounded.
        interrupt_fifo="$TEST_EVENT_DIR/interrupt"
        interrupt_helper=""
        if [ -n "$TIMEOUT_CMD" ] && mkfifo "$interrupt_fifo" 2>/dev/null && (exec 5<>"$interrupt_fifo") 2>/dev/null; then
            exec 5<>"$interrupt_fifo"
            (
                # the signals the trap ignores would be ignored by the commands run here too (an ignored signal is
                # inherited): the timeout command could not end its reader with SIGTERM
                trap - HUP INT TERM
                # this process is not the shell that waits for the test: the shell may wait for it between the check
                # in signal_test_group() and the signal (the ID would then have to be taken in that instant)
                if ! $TIMEOUT_CMD $TEST_INTERRUPT_WAIT sh -c 'read -r ended' <&5 2>/dev/null \
                        && test_is_shell_child $test_pid; then
                    echo "*** the run is interrupted, and the test did not end within ${TEST_INTERRUPT_WAIT}s:" \
                        "SIGKILL sent ***"
                    signal_test_group KILL $test_pid
                fi
            ) &
            interrupt_helper=$!
        elif test_is_shell_child $test_pid; then
            echo "*** the run is interrupted, and the runner cannot wait for the test for a limited time: SIGKILL" \
                "sent ***"
            signal_test_group KILL $test_pid
        fi
        # for the tests of run_tests.sh: reports that the trap waits for the test
        if [ -n "$QORE_TEST_RUNNER_TRAP_REPORT" ]; then
            echo waiting > "$QORE_TEST_RUNNER_TRAP_REPORT"
        fi
        wait $test_pid 2>/dev/null
        # what is left of the test's group: processes that handle or ignore the signal; when the per-test helper ran,
        # it already ended the test's group before reaping the test process, so do not signal it afterwards (without
        # the helper, keep the existing group kill).  If the helper died before writing helper-done after the test had
        # started (test-pid is non-empty), report it as the normal path does (children of a dead helper reparent above
        # the runner shell, so do not signal test_group).
        if [ "$TEST_HELPER_TOOL" != python3 ]; then
            sig_real_group=`resolve_real_test_pid "$test_pid"`
            end_test_group "$sig_real_group"
        elif [ $PLAIN_TIMEOUT -eq 0 ] && [ $MEASURE_TIME -eq 0 ] && [ -n "$TIMEOUT_CMD" ] \
                && [ -n "$TEST_EVENT_DIR" ] && [ -s "$TEST_EVENT_DIR/test-pid" ] \
                && [ ! -s "$TEST_EVENT_DIR/helper-done" ]; then
            echo "*** FAILURE: the per-test helper did not finish cleanup (it was killed or aborted); processes the test started may still be running ***"
        fi
        test_pid=""
        test_group=""
        if [ -n "$interrupt_helper" ]; then
            echo ended >&5
            wait $interrupt_helper 2>/dev/null
            exec 5>&-
        fi
        rm -f "$interrupt_fifo"
        end_test_survivors
    fi
    if [ "$3" = job ]; then
        exit $((128 + $2))
    fi
    remove_runner_files
    trap - 0 $1
    kill -$1 $$
    # if the signal did not end the shell
    exit $((128 + $2))
}
trap 'runner_signaled HUP 1' HUP
trap 'runner_signaled INT 2' INT
trap 'runner_signaled TERM 15' TERM
# A separate marker per runner also permits concurrent test shards.
TEST_START_MARKER=$(mktemp "$CORE_DIR_ABS/test-start.XXXXXX") || exit 1
# the core files there were when the current test started (see find_test_core())
TEST_CORES_BEFORE=$(mktemp "$CORE_DIR_ABS/test-cores.XXXXXX") || exit 1
# The FIFO through which a test and run_tests.sh report events to the watchdog of the test (see run_with_watchdog()),
# in a directory that only this runner uses: no other runner can open or remove it, whatever process IDs the runners
# have and whatever tree they share.  It was named after the runner's process ID in the core directory, so runners in
# containers that shared a tree, each of them process 2, used the same FIFO: another runner removed it between this
# runner's mkfifo and its open, which then made a regular file, and the watchdog took the end of that file for the
# time limit (a test was sent SIGUSR1 20 ms after it started and reported as having exceeded its 600 s limit).
TEST_EVENT_TMP=${TMPDIR:-/tmp}
TEST_EVENT_DIR=$(mktemp -d "${TEST_EVENT_TMP%/}/qore-test-events.XXXXXX") || exit 1
TEST_EVENT_FIFO="$TEST_EVENT_DIR/events"
UNHANDLED_SUMMARY="$TEST_EVENT_DIR/summary"
if [ "${QORE_TEST_STRICT_CTYPE}" = "1" ]; then
    if [ "`uname -s`" != "Linux" ]; then
        echo "ERROR: QORE_TEST_STRICT_CTYPE=1 is supported only on Linux (LD_PRELOAD)" >&2
        exit 1
    fi
    STRICT_CTYPE_SRC="$QORE_SOURCE_DIR/examples/test/runner/strict_ctype.c"
    if [ ! -f "$STRICT_CTYPE_SRC" ]; then
        echo "ERROR: QORE_TEST_STRICT_CTYPE=1: missing $STRICT_CTYPE_SRC" >&2
        exit 1
    fi
    TEST_STRICT_CTYPE_SO="$TEST_EVENT_DIR/strict_ctype.so"
    if ! ${CC:-cc} -shared -fPIC -O2 -o "$TEST_STRICT_CTYPE_SO" "$STRICT_CTYPE_SRC" -ldl; then
        echo "ERROR: QORE_TEST_STRICT_CTYPE=1: failed to compile $STRICT_CTYPE_SRC" >&2
        exit 1
    fi
fi

# A test that exceeds its time limit first has the native call stacks of its other processes printed (see
# capture_descendant_stacks() below), and is then sent SIGUSR1 when the signal cannot end it (see run_with_watchdog()):
# a QUnit test then prints the call stacks of all its threads and reports it through the event FIFO.  Once it has
# reported it, has ended, or QORE_TEST_STACK_DUMP_WAIT seconds (default 30) have passed, it is aborted (SIGABRT), so
# that it dumps core, and sent SIGKILL 60 seconds later.  A test that SIGUSR1 would end, without a core dump and
# without its call stacks, such as one that hangs before QUnit has installed its handler, or one run with signal
# handling disabled (-b), is aborted at once.  The watchdog aborts the test with any timeout command: its exit code is
# 124 when it ends the test, so the abort is not taken for a crash, as it is when BusyBox timeout ends a test (which
# keeps SIGTERM: see TIMEOUT_SIGNAL_OPTS).
TEST_STACK_DUMP_WAIT=${QORE_TEST_STACK_DUMP_WAIT:-30}
# the seconds a test may take to end after an interrupted run sent it a signal (see runner_signaled())
TEST_INTERRUPT_WAIT=${QORE_TEST_INTERRUPT_WAIT:-10}
TEST_TIMEOUT_SIGNAL=ABRT
TEST_SIGNALS_ENABLED=1
for opt in $QORE_TEST_OPTS; do
    case "$opt" in
        -b|--disable-signals) TEST_SIGNALS_ENABLED=0 ;;
    esac
done

# Before a test that exceeds its time limit is sent any signal, the native call stacks of all threads of every process
# of the test (test_stack_processes()) are printed where its output goes, each labelled with the process's ID and
# command line (qore#6888): the test's own process has its Qore call stacks (SIGUSR1) and its core, but a hang in a
# program that the test started showed only as a timeout.  The tools are tried in the order of QORE_TEST_STACK_TOOLS
# (default: gdb, then eu-stack, on Linux; sample, then lldb, on macOS), the next one when one is not installed or
# fails; gdb, eu-stack, lldb and sample are run with the options that print every thread's stack, any other command as
# "<command> <pid>".  In a CI job, gdb and eu-stack run as root through the job's helper
# (QORE_TEST_STACK_CAPTURE_HELPER; see examples/test/docker_test/ci-stack-capture.sh, which describes what it
# accepts); if it does not read its request, the tool runs as the runner's user.  A capture can change what the process
# does next: a debugger's attach stops it and resumes it, which ends some of its blocking system calls with EINTR
# (lldb: read(); gdb and eu-stack on Linux: epoll_wait() and sigtimedwait(), for example), while sample reads the
# threads of a suspended task, which is why it comes first on macOS.
#
# Each capture is ended with SIGKILL by the timeout command after QORE_TEST_STACK_CAPTURE_WAIT seconds (default 30),
# and the captures together take at most QORE_TEST_STACK_CAPTURE_TOTAL seconds (default 120; the checks before each
# capture, each limited to TEST_STACK_SCAN_WAIT seconds, count against it as well, except before the first one), so a
# debugger that hangs cannot hold up the run; a tool that is missing, fails or is ended for its time is reported, as
# is each process left without its stacks.  Every read of /proc that the scan of the test's processes makes is limited
# to TEST_STACK_SCAN_WAIT seconds too: a read of a process's environment or command line waits while the process holds
# the lock of its memory map, as one stuck in a page fault (D state, a hung NFS or FUSE file) does.  A debugger that is
# killed while attached can leave its target stopped (T): the test's process group is killed after the test (and, on
# Linux, every process with the test's mark), but on macOS a stopped process that left the group is not (as any
# process that leaves it; see exec_in_test_group()).  A debugger that cannot attach prints why.  An attach that the
# system refuses (ptrace's EPERM on Linux: yama's ptrace_scope lets a process that does not have CAP_SYS_PTRACE, such
# as a test run as an ordinary user, attach only to its own descendants, and the watchdog's debugger is not an ancestor
# of the test's processes; lldb's refusal on macOS) is reported in one line, and the test's other processes and tools
# are not tried (see stack_attach_refused()); the test is then signalled as without the captures.  The watchdog reads
# no event while it captures, so a run interrupted meanwhile ends its test once the captures have ended (see
# runner_signaled()).
TEST_STACK_CAPTURE_WAIT=${QORE_TEST_STACK_CAPTURE_WAIT:-30}
TEST_STACK_CAPTURE_TOTAL=${QORE_TEST_STACK_CAPTURE_TOTAL:-120}
# both are whole numbers of seconds, 1 to 999999999: shell arithmetic on anything else (2m, 1.5) is an error that ended
# the watchdog, which then never ended the test, and the timeout command takes 0 for no limit
if ! stack_number=`expr "x$TEST_STACK_CAPTURE_WAIT" : 'x0*\([1-9][0-9]\{0,8\}\)$'`; then
    echo "run_tests.sh: QORE_TEST_STACK_CAPTURE_WAIT=$TEST_STACK_CAPTURE_WAIT is not a whole number of" \
        "seconds from 1 to 999999999: 30 is used" >&2
    stack_number=30
fi
TEST_STACK_CAPTURE_WAIT=$stack_number
if ! stack_number=`expr "x$TEST_STACK_CAPTURE_TOTAL" : 'x0*\([1-9][0-9]\{0,8\}\)$'`; then
    echo "run_tests.sh: QORE_TEST_STACK_CAPTURE_TOTAL=$TEST_STACK_CAPTURE_TOTAL is not a whole number of" \
        "seconds from 1 to 999999999: 120 is used" >&2
    stack_number=120
fi
TEST_STACK_CAPTURE_TOTAL=$stack_number
# the limit of each scan of the processes of a test and of each read of a process's command line (see above)
TEST_STACK_SCAN_WAIT=10
if [ -n "$QORE_TEST_STACK_TOOLS" ]; then
    TEST_STACK_TOOLS=$QORE_TEST_STACK_TOOLS
elif [ "`uname -s`" = Darwin ]; then
    TEST_STACK_TOOLS="sample lldb"
else
    TEST_STACK_TOOLS="gdb eu-stack"
fi

# Prints the IDs of the living processes of the given test process ($1), deepest child before its parent (ties broken by
# PID ascending), without the test's own or its helper ($2, when running under the per-test subreaper helper): those
# that descend from the helper or test, and those in the test's process group (it leads one).  Processes in state Z
# (with at most one thread on Linux, matching process_ended()) or X/x are left out, with one notice line on stderr
# reporting their count.  NEVER reads /proc/*/environ or foreign processes.
test_stack_processes() {
    stack_root_pid=$1
    stack_helper_pid=${2:-}
    if [ -r /proc/self/stat ]; then
        $TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT awk -v stack_root=$stack_root_pid \
                -v helper_root="$stack_helper_pid" 'BEGIN {
            for (i = 1; i < ARGC; ++i) {
                f = ARGV[i]
                if ((getline line < f) > 0) {
                    last = 0
                    while ((j = index(substr(line, last + 1), ")")) > 0) {
                        last += j
                    }
                    split(substr(line, last + 2), field, " ")
                    pid = f
                    sub(/^\/proc\//, "", pid)
                    sub(/\/stat$/, "", pid)
                    state[pid] = field[1]
                    parent[pid] = field[2]
                    group[pid] = field[3]
                    threads[pid] = field[18] + 0
                }
                close(f)
            }
            found[stack_root] = 1
            depth[stack_root] = 0
            if (helper_root != "") {
                found[helper_root] = 1
                depth[helper_root] = 0
            }
            do {
                added = 0
                for (p in parent) {
                    if (!(p in found) && (parent[p] in found)) {
                        found[p] = 1
                        depth[p] = depth[parent[p]] + 1
                        added = 1
                    }
                }
            } while (added)
            for (p in group) {
                if (group[p] == stack_root && !(p in found)) {
                    found[p] = 1
                    depth[p] = 1
                }
            }
            for (round = 0; round < 1000; ++round) {
                changed = 0
                for (p in parent) {
                    if (!(p in found) && (parent[p] in found)) {
                        found[p] = 1
                        depth[p] = depth[parent[p]] + 1
                        changed = 1
                    } else if ((p in found) && (parent[p] in found) && p != stack_root && p != helper_root \
                            && depth[p] <= depth[parent[p]]) {
                        depth[p] = depth[parent[p]] + 1
                        changed = 1
                    }
                }
                if (!changed) {
                    break
                }
            }
            skipped = 0
            n = 0
            for (p in found) {
                if (p == stack_root || (helper_root != "" && p == helper_root) || p !~ /^[0-9]+$/) {
                    continue
                }
                if (state[p] == "X" || state[p] == "x" || (state[p] == "Z" && threads[p] <= 1)) {
                    ++skipped
                    continue
                }
                out[++n] = p
            }
            if (skipped > 0) {
                printf "*** skipped %d zombie/dead %s of test %s (state Z/X) ***\n",
                    skipped, (skipped == 1 ? "process" : "processes"), stack_root > "/dev/stderr"
            }
            for (i = 2; i <= n; ++i) {
                key = out[i]
                kd = depth[key]
                kp = key + 0
                j = i - 1
                while (j >= 1 && (depth[out[j]] < kd || (depth[out[j]] == kd && (out[j] + 0) > kp))) {
                    out[j + 1] = out[j]
                    --j
                }
                out[j + 1] = key
            }
            for (i = 1; i <= n; ++i) {
                print out[i]
            }
            exit
        }' /proc/[0-9]*/stat
        case $? in
            124|137)
                echo "*** the scan of the processes of test $stack_root_pid (/proc/*/stat) did not end within" \
                    "${TEST_STACK_SCAN_WAIT}s ***" >&2
                ;;
        esac
    else
        $TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT ps -A -o pid= -o ppid= -o pgid= -o stat= 2>/dev/null \
                | awk -v root=$stack_root_pid -v helper_root="$stack_helper_pid" '
            { parent[$1] = $2; group[$1] = $3; state[$1] = $4 }
            END {
                found[root] = 1
                depth[root] = 0
                if (helper_root != "") {
                    found[helper_root] = 1
                    depth[helper_root] = 0
                }
                do {
                    added = 0
                    for (p in parent) {
                        if (!(p in found) && (parent[p] in found)) {
                            found[p] = 1
                            depth[p] = depth[parent[p]] + 1
                            added = 1
                        }
                    }
                } while (added)
                # the test leads its group: the group is the test
                if (group[root] == root) {
                    for (p in group) {
                        if (group[p] == root && !(p in found)) {
                            found[p] = 1
                            depth[p] = 1
                        }
                    }
                } else if (root in group) {
                    printf "*** test %s does not lead a process group: the processes it started that another process" \
                        " adopted are not found ***\n", root > "/dev/stderr"
                }
                for (round = 0; round < 1000; ++round) {
                    changed = 0
                    for (p in parent) {
                        if (!(p in found) && (parent[p] in found)) {
                            found[p] = 1
                            depth[p] = depth[parent[p]] + 1
                            changed = 1
                        } else if ((p in found) && (parent[p] in found) && p != root && p != helper_root \
                                && depth[p] <= depth[parent[p]]) {
                            depth[p] = depth[parent[p]] + 1
                            changed = 1
                        }
                    }
                    if (!changed) {
                        break
                    }
                }
                skipped = 0
                n = 0
                for (p in found) {
                    if (p == root || (helper_root != "" && p == helper_root) || p !~ /^[0-9]+$/) {
                        continue
                    }
                    if (state[p] ~ /^[ZXx]/) {
                        ++skipped
                        continue
                    }
                    out[++n] = p
                }
                if (skipped > 0) {
                    printf "*** skipped %d zombie/dead %s of test %s (state Z/X) ***\n",
                        skipped, (skipped == 1 ? "process" : "processes"), root > "/dev/stderr"
                }
                for (i = 2; i <= n; ++i) {
                    key = out[i]
                    kd = depth[key]
                    kp = key + 0
                    j = i - 1
                    while (j >= 1 && (depth[out[j]] < kd || (depth[out[j]] == kd && (out[j] + 0) > kp))) {
                        out[j + 1] = out[j]
                        --j
                    }
                    out[j + 1] = key
                }
                for (i = 1; i <= n; ++i) {
                    print out[i]
                }
            }'
    fi
}

# Returns 0 if the given process ($2) is still a process of the given test process ($1, or helper $3): checks parent
# chain and process group via /proc/<pid>/stat only (never /proc/*/environ).
test_stack_process_check() {
    if [ -r /proc/self/stat ]; then
        $TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT awk -v stack_check=$2 -v root=$1 -v helper_root="${3:-}" 'BEGIN {
            p = stack_check
            for (n = 0; n < 100000 && p > 1; ++n) {
                f = "/proc/" p "/stat"
                if ((getline line < f) <= 0) {
                    break
                }
                close(f)
                last = 0
                while ((j = index(substr(line, last + 1), ")")) > 0) {
                    last += j
                }
                split(substr(line, last + 2), field, " ")
                if ((n == 0 && field[3] == root) || field[2] == root || (helper_root != "" && field[2] == helper_root)) {
                    exit 0
                }
                p = field[2]
            }
            exit 1
        }' 2>/dev/null
    else
        case "
`test_stack_processes $1 ${3:-} 2>/dev/null`
" in
            *"
$2
"*) return 0 ;;
        esac
        return 1
    fi
}

# Prints a safe name for an owned process ($1): comm only, plus script basename when comm is "qore" (never full cmdline).
process_command_line() {
    if [ -r /proc/self/stat ]; then
        pcl_stat=`$TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT cat /proc/$1/stat 2>/dev/null`
        if [ -n "$pcl_stat" ]; then
            pcl_comm=${pcl_stat#*(}
            pcl_comm=${pcl_comm%)*}
            if [ "$pcl_comm" = qore ] && [ -r "/proc/$1/cmdline" ]; then
                pcl_script=`$TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT cat /proc/$1/cmdline 2>/dev/null | tr '\0' '\n' | awk '
                    NR == 1 { next }
                    /^-/{ next }
                    /\.(qtest|q|qr)$/ { n = split($0, a, "/"); print a[n]; exit }
                    first == "" { n = split($0, a, "/"); first = a[n] }
                    END { if (first != "") print first }'`
                if [ -n "$pcl_script" ]; then
                    printf '%s (%s)\n' "$pcl_comm" "$pcl_script"
                    return
                fi
            fi
            printf '%s\n' "$pcl_comm"
        fi
    else
        pcl_comm=`$TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT ps -o comm= -p $1 2>/dev/null`
        pcl_comm=`printf '%s' "${pcl_comm##*/}" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//'`
        printf '%s\n' "$pcl_comm"
    fi
}

# Returns 0 if the given process has ended: it is gone, or a zombie (or dead) that its parent has not reaped yet, to
# which a debugger cannot attach either (gdb then prints the same notice as for a refused attach).  On Linux, a
# process whose main thread has ended while its other threads run shows that thread as a zombie: it has not ended if
# it has another thread (the 20th field of its stat, the 18th after the command name).
process_ended() {
    if [ -r /proc/self/stat ]; then
        # the file is an argument, so that its open is limited too; the state follows the command name, which is in
        # parentheses and may contain either
        stack_stat=`$TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT cat /proc/$1/stat 2>/dev/null`
        stack_state=${stack_stat##*) }
        stack_threads=`printf '%s\n' "$stack_state" | awk '{ print $18 }'`
        stack_state=${stack_state%% *}
        if [ "$stack_state" = Z ] && [ "${stack_threads:-1}" -gt 1 ] 2>/dev/null; then
            return 1
        fi
    else
        stack_state=`$TIMEOUT_CMD -s KILL $TEST_STACK_SCAN_WAIT ps -o stat= -p $1 2>/dev/null`
        stack_state=`printf '%s' "$stack_state" | tr -d ' '`
    fi
    case "$stack_state" in
        ''|Z*|X*|x*) return 0 ;;
    esac
    return 1
}

# Runs gdb or eu-stack (the first argument) on the given process with the given time limit in seconds through the CI
# job's helper (see above), as root; prints its output, and returns the tool's exit code, 126 if the helper refused the
# request, 137 if it did not answer in time, or 125 if it did not read the request (the tool is then run as the
# runner's user).  The answer comes through a FIFO in the runner's own directory, which the helper opens as the
# runner's user.
runs_stack_helper() {
    # the helper takes a limit of at most 300 s (see ci-stack-capture.sh)
    stack_h_tool=$1
    stack_h_pid=$2
    stack_h_secs=$3
    stack_h_root=$4
    if [ $stack_h_secs -gt 300 ]; then
        stack_h_secs=300
    fi
    stack_reply="${TEST_EVENT_DIR:-${TMPDIR:-/tmp}}/stack-reply.$$"
    rm -f "$stack_reply" "$stack_reply.out"
    if ! mkfifo -m 600 "$stack_reply" 2>/dev/null; then
        echo "*** the FIFO for the answer of the stack capture helper cannot be made: $stack_reply ***"
        return 125
    fi
    # one line, which a FIFO takes whole; the helper holds its FIFO open, so the open blocks only if it has ended
    if ! $TIMEOUT_CMD -s KILL 5 sh -c 'printf "%s\n" "$2" > "$1"' sh "$QORE_TEST_STACK_CAPTURE_HELPER" \
            "$stack_h_pid $stack_h_secs $stack_h_root $stack_h_tool $stack_reply" 2>/dev/null; then
        rm -f "$stack_reply"
        echo "*** the stack capture helper ($QORE_TEST_STACK_CAPTURE_HELPER) does not read its requests: $stack_h_tool runs" \
            "as the runner's user ***"
        return 125
    fi
    # the answer is read up to its status line, which ends it, not up to the end of the FIFO: a read that waits when
    # the helper closes it can miss the end on macOS (#8000)
    $TIMEOUT_CMD -s KILL $(($stack_h_secs + 30)) awk '{ print; fflush() } /^qore-stack-capture-status: / { exit }' \
        "$stack_reply" > "$stack_reply.out" 2>/dev/null
    rm -f "$stack_reply"
    grep -v '^qore-stack-capture-status: ' "$stack_reply.out" 2>/dev/null
    stack_status=`sed -n 's/^qore-stack-capture-status: \([0-9][0-9]*\)$/\1/p' "$stack_reply.out" 2>/dev/null | \
        tail -1`
    rm -f "$stack_reply.out"
    if [ -z "$stack_status" ]; then
        echo "*** the stack capture helper did not answer within $(($stack_h_secs + 30))s ***"
        return 137
    fi
    return $stack_status
}

# Runs the given stack tool on the given process with the given time limit in seconds (see above); its exit code
runs_stack_tool() {
    case "$1" in
        gdb|eu-stack)
            if [ -n "$QORE_TEST_STACK_CAPTURE_HELPER" ] && [ -p "$QORE_TEST_STACK_CAPTURE_HELPER" ]; then
                runs_stack_helper "$@"
                stack_helper_rc=$?
                if [ $stack_helper_rc -ne 125 ]; then
                    return $stack_helper_rc
                fi
            fi
            ;;
    esac
    case "$1" in
        gdb)
            DEBUGINFOD_URLS= $TIMEOUT_CMD -s KILL $3 gdb -nx -batch -iex "set debuginfod enabled off" -p $2 \
                -ex "thread 1" -ex "bt" -ex "thread apply all bt"
            ;;
        eu-stack) DEBUGINFOD_URLS= $TIMEOUT_CMD -s KILL $3 eu-stack -p $2 ;;
        lldb) $TIMEOUT_CMD -s KILL $3 lldb --no-lldbinit --batch -p $2 -o "thread backtrace all" -o detach ;;
        sample) $TIMEOUT_CMD -s KILL $3 sample $2 1 -file /dev/stdout ;;
        *) $TIMEOUT_CMD -s KILL $3 "$1" $2 ;;
    esac
}

# Returns 0 if the given output of a stack tool shows that the system refused to let it attach, whatever the tool's
# exit code (gdb 17 prints "Could not attach to process.  ..." and "ptrace: <error>." and exits with 0): on Linux,
# gdb's "ptrace: " and "Could not attach to process" lines, eu-stack's error for its attach, or the CI job's helper's
# "ptrace restricted" refusal (see runs_stack_helper()); on macOS, lldb's "error: attach failed: ... Not allowed to
# attach to process".  The patterns are anchored at the start of a line, so that a stack does not match them.  A
# process that has ended gives the same lines ("ptrace: No such process."): the caller checks that first.
stack_attach_failed() {
    if [ -r /proc/self/stat ]; then
        grep -q -E '^(ptrace: |Could not attach to process|eu-stack: .*(Operation not permitted|Permission denied))' \
            "$1" 2>/dev/null \
            || grep -q '^qore-stack-capture: refused: ptrace restricted' "$1" 2>/dev/null
    else
        grep -q -E '^error: attach failed: .*Not allowed to attach to process' "$1" 2>/dev/null
    fi
}

# Prints why the system refused to let a stack tool attach to the given process, in one line, with the processes given
# after it, which are not captured (see above): on Linux, yama's ptrace_scope, or the container's seccomp profile or
# capabilities, decide for every process alike; on macOS, the system decides for the debugger (developer tools access)
# and for the process (a system binary, or one built with the hardened runtime)
stack_attach_refused() {
    stack_refused_pid=$1
    shift
    if [ -r /proc/self/stat ]; then
        stack_scope=`cat /proc/sys/kernel/yama/ptrace_scope 2>/dev/null`
        case "$stack_scope" in
            1)
                stack_why="without CAP_SYS_PTRACE a process may attach only to its own descendants, and the"
                stack_why="$stack_why watchdog's debugger is not an ancestor of the test's processes"
                ;;
            2) stack_why="only a process with CAP_SYS_PTRACE may attach" ;;
            3) stack_why="no process may attach" ;;
            *) stack_why="the container's seccomp profile or missing CAP_SYS_PTRACE forbid the attach" ;;
        esac
        echo "*** ptrace restricted: yama ptrace_scope=${stack_scope:-unset}, no stacks captured (processes $*):" \
            "$stack_why ***"
    else
        echo "*** ptrace restricted: the system does not allow lldb to attach to process $stack_refused_pid, no" \
            "stacks captured (processes $*): it allows a debugger to attach only with developer tools access" \
            "(DevToolsSecurity), and never to a system binary or a program built with the hardened runtime ***"
    fi
}

# Prints the native call stacks of every process of the given test process (see above).  It cannot fail the watchdog,
# and returns only once every capture has ended.
capture_descendant_stacks() {
    if [ -z "$TIMEOUT_CMD" ]; then
        return 0
    fi
    # each tool's output goes through a file in the runner's own directory, so that a refused attach can be explained;
    # the scan's reports go through it too, as its output is the list
    stack_out="${TEST_EVENT_DIR:-${TMPDIR:-/tmp}}/stacks.$$"
    stack_pids=`test_stack_processes $1 ${2:-} 2> "$stack_out"`
    cat "$stack_out" 2>/dev/null
    if [ -z "$stack_pids" ]; then
        rm -f "$stack_out"
        return 0
    fi
    # Record every child before any attach can stop it or use up the capture budget.
    for pid in $stack_pids; do
        print_test_threads "before stack capture" "$pid"
    done
    # ExecModeHarness reads its temporary stderr file only after the child returns. Never drain
    # a pipe or follow a pathname supplied by the child. Pin fd 2 before checking its type and name.
    if [ -d /proc/self/fd ] && command -v python3 >/dev/null 2>&1; then
        $TIMEOUT_CMD -s KILL 3 python3 -I -S -c '
import os, stat, sys
for pid in sys.argv[1:]:
    try:
        fd = os.open("/proc/" + pid + "/fd/2", os.O_PATH)
        try:
            path = "/proc/self/fd/" + str(fd)
            info = os.fstat(fd)
            name = os.path.basename(os.readlink(path))
            if not (stat.S_ISREG(info.st_mode) and info.st_uid == os.geteuid()
                    and info.st_mode & 0o077 == 0 and info.st_size
                    and name.startswith("qore-exec-mode-") and name.endswith(".err")):
                continue
            with open(path, "rb") as stream:
                stream.seek(max(0, info.st_size - 4096))
                data = stream.read(4096)
            print("*** end of stderr of process %s (ExecModeHarness) ***" % pid)
            print(data.decode("utf-8", "replace"))
        finally:
            os.close(fd)
    except OSError:
        pass
' $stack_pids </dev/null 2>/dev/null 4>&-
    fi
    stack_tools=""
    for tool in $TEST_STACK_TOOLS; do
        if command -v "$tool" > /dev/null 2>&1; then
            stack_tools="$stack_tools $tool"
        fi
    done
    if [ -z "$stack_tools" ]; then
        echo "*** the native call stacks of the processes of test $1 cannot be captured: none of the tools" \
            "($TEST_STACK_TOOLS) is installed ***"
    fi
    # the first capture has the whole of the total time (up to the limit of one), taken with the same clock reading as
    # the end of the total, so that a second that begins in between does not shorten it
    stack_now=`date +%s`
    stack_end=$((stack_now + TEST_STACK_CAPTURE_TOTAL))
    stack_secs=$TEST_STACK_CAPTURE_TOTAL
    stack_refused=0
    for pid in $stack_pids; do
        printf '%s\n' "*** native call stacks of process $pid (a process of test $1): `process_command_line $pid` ***"
        if process_ended $pid; then
            echo "*** process $pid has ended ***"
            stack_secs=""
            continue
        fi
        stack_done=0
        for tool in $stack_tools; do
            if [ -z "$stack_secs" ]; then
                stack_secs=$((stack_end - `date +%s`))
            fi
            if [ $stack_secs -gt $TEST_STACK_CAPTURE_WAIT ]; then
                stack_secs=$TEST_STACK_CAPTURE_WAIT
            fi
            if [ $stack_secs -le 0 ]; then
                echo "*** process $pid: not captured, as the captures have taken their ${TEST_STACK_CAPTURE_TOTAL}s" \
                    "(QORE_TEST_STACK_CAPTURE_TOTAL) ***"
                stack_done=1
                break
            fi
            # the list is as old as the captures before (see test_stack_process_check())
            if ! test_stack_process_check $1 $pid ${2:-}; then
                echo "*** process $pid is no longer found among the processes of the test ***"
                stack_done=1
                break
            fi
            # the tool has no terminal input and not the watchdog's event FIFO (descriptor 4)
            stack_root_arg="$1${2:+.$2}"
            runs_stack_tool $tool $pid $stack_secs "$stack_root_arg" < /dev/null > "$stack_out" 2>&1 4>&-
            stack_rc=$?
            cat "$stack_out" 2>/dev/null
            stack_limit=$stack_secs
            stack_secs=""
            case $stack_rc in
                124|137)
                    echo "*** process $pid: $tool did not end within ${stack_limit}s and was killed ***"
                    stack_done=1
                    break
                    ;;
            esac
            # An attach that the system refuses, whatever the tool's exit code, is refused for the other processes and
            # tools too: one line says so, and no other is tried, so a test whose stacks cannot be read does not report
            # it for each of them.  A process that ended meanwhile gives the same notice, and is reported as ended.
            if stack_attach_failed "$stack_out"; then
                if process_ended $pid; then
                    echo "*** process $pid has ended ***"
                    stack_done=1
                    break
                fi
                stack_attach_refused $pid `printf '%s\n' $stack_pids | awk -v pid=$pid '$1 == pid { found = 1 } found'`
                stack_refused=1
                break
            fi
            if [ $stack_rc -eq 0 ]; then
                stack_done=1
                break
            fi
            echo "*** process $pid: $tool failed (exit code $stack_rc) ***"
        done
        stack_secs=""
        if [ $stack_refused -eq 1 ]; then
            break
        fi
        if [ $stack_done -eq 0 ] && [ -n "$stack_tools" ]; then
            echo "*** process $pid: no tool could capture its call stacks ***"
        fi
    done
    rm -f "$stack_out"
    echo "*** end of the native call stacks of the processes of test $1 ***"
    return 0
}

# The events that the watchdog of a test reads from the event FIFO, one per line:
# - "handler <pid>": QUnit has installed its SIGUSR1 handler, which prints the call stacks of the test's threads, in
#   process <pid> (see qlib/QUnit.qm)
# - "dumped": that handler has printed them
# - "exit": the test has ended (run_with_watchdog())

# Prints the events read from the event FIFO (open on fd 4), one per line as "event <event>", until one of the events
# given after the number of seconds has been read or the time has passed; prints "eof" if the FIFO ends instead.
# Returns 0 when an event given or the end of the FIFO has been read, and the status of the timeout command when the
# time has passed: 124 (GNU and uutils timeout), or 143 when BusyBox timeout has ended the read with SIGTERM.  The
# reader has the FIFO open for writing as well, so a FIFO never ends: what ends is a file that is not the FIFO.
read_test_event() {
    read_secs=$1
    shift
    $TIMEOUT_CMD $read_secs sh -c '
        while IFS= read -r event; do
            printf "event %s\n" "$event"
            for end in "$@"; do
                if [ "$event" = "$end" ]; then
                    exit 0
                fi
            done
        done
        echo eof' sh "$@" <&4 2>/dev/null
}

# Prints a message of the watchdog where the output of the test goes (TEST_LOG in a parallel run)
watchdog_message() {
    if [ -n "$TEST_LOG" ]; then
        echo "$@" >> "$TEST_LOG"
    else
        echo "$@"
    fi
}

# Returns 0 if descriptor 4, open for reading and writing, is a FIFO (or a pipe): a line written to it is read back
# from it.  The lines before it, which a process left by an earlier test that still has the FIFO's name may have
# written, are skipped (and so dropped); the line names the test (TEST_PROCESS_MARK), so it is not one of theirs.  A
# regular file it might be instead ends without the line (its offset is after the line written), as does /dev/null, so
# the check never waits: a FIFO has the line.  The descriptor itself is checked: on macOS, stat() of /dev/fd/4 was seen
# to describe descriptor 4 of another process that looked up /dev/fd/4 at the same time (qore#7931).
event_fd_is_fifo() {
    fifo_check_line="fifo-check $TEST_PROCESS_MARK"
    echo "$fifo_check_line" 2>/dev/null >&4 || return 1
    while IFS= read -r fifo_check 2>/dev/null <&4; do
        if [ "$fifo_check" = "$fifo_check_line" ]; then
            return 0
        fi
    done
    return 1
}

# Runs a test (the arguments after the time limit) with its time limit; returns the test's exit code, or 124 if it
# exceeded its time limit.  Sets WATCHDOG_TEST_EXIT to the test's own exit code, WATCHDOG_TIMED_OUT to 1 if the
# watchdog ended the test as it exceeded its time limit, and WATCHDOG_ERROR to 1 if the watchdog failed; both are 0
# otherwise.  A watchdog that fails never ends a test for it, and never reports it as having exceeded its time limit;
# the test's result is its own, and the run fails as a harness error (see WATCHDOG_ERROR_TESTS).
run_with_watchdog() {
    limit=$1
    shift
    WATCHDOG_TIMED_OUT=0
    WATCHDOG_ERROR=0
    rm -f "$TEST_EVENT_FIFO"
    if [ -n "$TEST_EVENT_DIR" ]; then
        rm -f "$TEST_EVENT_DIR/test-pid" "$TEST_EVENT_DIR/test-pid.tmp" \
            "$TEST_EVENT_DIR/survivors" "$TEST_EVENT_DIR/survivors.tmp" \
            "$TEST_EVENT_DIR/excused" "$TEST_EVENT_DIR/excused.tmp" \
            "$TEST_EVENT_DIR/timed-out"
    fi
    # The FIFO is opened for reading and writing, so that neither the writes below nor the test's block; a redirection
    # of exec that fails ends the shell, so it is opened in a subshell first.  Descriptor 4 must be the FIFO: a read of
    # any other file ends at once without an event, which the watchdog would take for the end of its events.
    # A read-write redirection creates the file it opens if it is missing, so the FIFO is opened only once its name is
    # known to be a FIFO: in the directory of the test's events, which only this runner makes, writes and removes
    # (see TEST_EVENT_DIR and run_tests_parallel()), so it is still the FIFO when it is opened, and the open never
    # makes a file.  The descriptor is then checked by itself (see event_fd_is_fifo()), not by the name /dev/fd/4: on
    # macOS, stat() of /dev/fd/<n> can describe descriptor <n> of another process that looks up the same name at the
    # same time, so the check failed for a FIFO that was opened (qore#7931).
    watchdog_fifo=0
    if ! mkfifo "$TEST_EVENT_FIFO"; then
        watchdog_fifo_error="cannot be made"
    elif [ ! -p "$TEST_EVENT_FIFO" ]; then
        watchdog_fifo_error="was removed after it was made, before it was opened"
    elif ! (exec 4<>"$TEST_EVENT_FIFO") 2>/dev/null; then
        watchdog_fifo_error="cannot be opened"
    else
        exec 4<>"$TEST_EVENT_FIFO"
        if event_fd_is_fifo; then
            watchdog_fifo=1
        else
            exec 4>&-
            watchdog_fifo_error="was opened, but the descriptor opened is not the FIFO"
        fi
    fi
    # Without the FIFO, the time limit is kept by the timeout command
    if [ $watchdog_fifo -eq 0 ]; then
        rm -f "$TEST_EVENT_FIFO"
        watchdog_message "*** WATCHDOG ERROR: the watchdog's event FIFO $TEST_EVENT_FIFO $watchdog_fifo_error:" \
            "the test is run with a plain time limit ***"
        WATCHDOG_ERROR=1
        PLAIN_TIMEOUT=1
        if [ -n "$TEST_LOG" ]; then
            $TIMEOUT_CMD $TIMEOUT_SIGNAL_OPTS $limit "$@" >> "$TEST_LOG" 2>&1
        else
            $TIMEOUT_CMD $TIMEOUT_SIGNAL_OPTS $limit "$@"
        fi
        WATCHDOG_TEST_EXIT=$?
        return $WATCHDOG_TEST_EXIT
    fi
    test_before_pid=$!
    test_starting=1
    # a parallel run writes the output of the test to its log (TEST_LOG).  The test runs in a process group of its
    # own (see exec_in_test_group()); the mark is in its environment from the start, so that the process has it also
    # before the command that makes the group has replaced itself with the test
    # Linux libqore records the kernel's sender PID when the test's default signal handler exits with
    # 128 + signal. The parent PID makes the diagnostic specific to the test itself.
    QORE_TEST_SIGNAL_PARENT="$RUNNER_SHELL_PID"
    if [ -n "$TEST_LOG" ]; then
        (
            QORE_TEST_EVENT_FIFO="$TEST_EVENT_FIFO" QORE_TEST_PROCESS_MARK="$TEST_PROCESS_MARK"
            export QORE_TEST_EVENT_FIFO QORE_TEST_PROCESS_MARK QORE_TEST_SIGNAL_PARENT
            exec_in_test_group "$@"
        ) 4>&- >> "$TEST_LOG" 2>&1 &
    else
        (
            QORE_TEST_EVENT_FIFO="$TEST_EVENT_FIFO" QORE_TEST_PROCESS_MARK="$TEST_PROCESS_MARK"
            export QORE_TEST_EVENT_FIFO QORE_TEST_PROCESS_MARK QORE_TEST_SIGNAL_PARENT
            exec_in_test_group "$@"
        ) 4>&- &
    fi
    test_pid=$!
    test_group=$test_pid
    test_starting=0
    # the process of the test (env executes qore), whose core is found by its process ID (see find_test_core())
    TEST_PID=$test_pid
    # The watchdog reads the test's events until its time limit, and ends the test when the limit has passed.  Its exit
    # status has bit 0 set if the limit has passed, and bit 1 if its read of the FIFO failed.
    watchdog_before_pid=$!
    watchdog_starting=1
    (
        # the watchdog's messages go where the test's output goes
        if [ -n "$TEST_LOG" ]; then
            exec >> "$TEST_LOG" 2>&1
        fi
        status=0

        # Reads events into events (see read_test_event()); returns 0 if one of the events given after the number of
        # seconds has been read, 1 if the time has passed, and 2 if the read ended otherwise, which it cannot, as
        # descriptor 4 is the FIFO, which the reader also has open for writing
        watchdog_wait() {
            events=`read_test_event "$@"`
            case $? in
                0)
                    case "$events" in
                        eof|*"
eof") ;;
                        *) return 0 ;;
                    esac
                    ;;
                124|143) return 1 ;;
            esac
            if [ $((status & 2)) -eq 0 ]; then
                echo "*** WATCHDOG ERROR: the watchdog's read of its event FIFO ended without an event ***"
                status=$((status | 2))
            fi
            return 2
        }

        # Returns 0 if the given event has been read
        watchdog_got() {
            case "
$events
" in
                *"
event $1
"*) return 0 ;;
            esac
            return 1
        }

        # Resolves the real test PID (written by the per-test helper) when helper mode is active, or test_pid otherwise.
        watchdog_real_pid() {
            if [ "$TEST_HELPER_TOOL" = python3 ] && [ -n "$TEST_EVENT_DIR" ]; then
                wr_wait=0
                while [ $wr_wait -lt 20 ] && [ ! -r "$TEST_EVENT_DIR/test-pid" ] && test_is_shell_child $test_pid; do
                    sleep 0.05
                    wr_wait=$((wr_wait + 1))
                done
                if [ -r "$TEST_EVENT_DIR/test-pid" ]; then
                    wr_pid=""
                    read -r wr_pid < "$TEST_EVENT_DIR/test-pid" 2>/dev/null
                    case "$wr_pid" in
                        ''|*[!0-9]*) ;;
                        *) echo "$wr_pid"; return 0 ;;
                    esac
                fi
            fi
            echo "$test_pid"
        }

        # Returns 0 if SIGUSR1 cannot end the test, which is then sent it for the call stacks of its threads: QUnit has
        # reported that it has installed its handler in the test's own process, or, on Linux, the test catches the
        # signal with a signal handler, or every thread of the test blocks it (the masks in /proc/<pid>/task/*/status;
        # /proc is QORE_TEST_PROC if set, for the tests of run_tests.sh).  Otherwise the signal's default action would
        # end the test, without a core dump and without its call stacks.  The masks do not show a Qore handler: Qore's
        # signal thread waits for the signals that have one with sigwait(), and while it waits, Linux shows them as
        # unblocked in that thread, as it shows the signals that have none.
        usr1_cannot_end_test() {
            u_pid=${real_test_pid:-$test_pid}
            if watchdog_got "handler $u_pid"; then
                return 0
            fi
            proc=${QORE_TEST_PROC:-/proc}
            if [ ! -d "$proc/$u_pid/task" ]; then
                return 1
            fi
            # the number of SIGUSR1, which depends on the architecture
            usr1=1
            while [ $usr1 -le 64 ] && [ "`kill -l $usr1 2>/dev/null`" != USR1 ]; do
                usr1=$((usr1 + 1))
            done
            if [ $usr1 -gt 64 ]; then
                return 1
            fi
            # the masks are in hexadecimal, signal 1 in the lowest bit.  The bit's value in its digit (1, 2, 4 or 8) is
            # looked up, not computed with "^": a BusyBox awk built without math support (as Ubuntu's busybox package)
            # rejects the whole program for it, so the check failed and a test that handles SIGUSR1 was aborted at once,
            # without its call stacks
            cat "$proc/$u_pid"/task/*/status 2>/dev/null | awk -v sig=$usr1 '
                function has_signal(mask,   digit) {
                    digit = substr(mask, length(mask) - int((sig - 1) / 4), 1)
                    if (digit == "") {
                        return 0
                    }
                    return int((index("0123456789abcdef", tolower(digit)) - 1) / substr("1248", (sig - 1) % 4 + 1, 1)) % 2
                }
                $1 == "SigBlk:" { ++threads; if (has_signal($2)) ++blocked }
                $1 == "SigCgt:" && has_signal($2) { caught = 1 }
                END { exit !(threads > 0 && (caught || blocked == threads)) }'
        }

        # On Linux, prints the state of each thread of the test (its stat and wchan in /proc/<pid>/task/<tid>), the
        # pressure stall information of the machine (/proc/pressure) and the CPU and memory events of the test's cgroup
        # (QORE_TEST_CGROUP, by default its cgroup v2 directory), whatever of them can be read; the argument says when.  It
        # tells a thread that is runnable but not scheduled (R) from one that waits in the kernel (D, a page fault or
        # I/O) or sleeps (S), and the CPU time each one has used: a core shows only where each thread was (qore#5744:
        # a background compile thread that got no CPU for 445 s, at a user-mode address in LLVM).  It cannot fail the
        # watchdog: a file that ends or goes away while it is read is skipped.
        print_test_threads() {
            thread_pid=${2:-${real_test_pid:-$test_pid}}
            proc=${QORE_TEST_PROC:-/proc}
            if [ ! -d "$proc/$thread_pid/task" ]; then
                return 0
            fi
            ticks=`getconf CLK_TCK 2>/dev/null`
            echo "*** threads of process $thread_pid $1 (state, CPU time in 1/${ticks:-100} s, kernel wait channel) ***"
            for task in "$proc/$thread_pid"/task/*; do
                stat=`cat "$task/stat" 2>/dev/null` || continue
                wchan=`cat "$task/wchan" 2>/dev/null`
                # the command name is between the first "(" and the last ")", and may contain either
                printf '%s\n' "$stat" | awk -v wchan="${wchan:-?}" '{
                    s = $0
                    first = index(s, "(")
                    last = 0
                    while ((i = index(substr(s, last + 1), ")")) > 0) {
                        last += i
                    }
                    if (!first || last <= first) {
                        next
                    }
                    n = split(substr(s, last + 2), f, " ")
                    if (n < 13) {
                        next
                    }
                    printf "    thread %s (%s): state %s, user %s, system %s, wchan %s\n", substr(s, 1, first - 2),
                        substr(s, first + 1, last - first - 1), f[1], f[12], f[13], wchan
                }' 2>/dev/null
            done
            # Machine pressure and cgroup counters belong to the test snapshot only.
            if [ -n "$2" ]; then
                return 0
            fi
            for resource in cpu memory io; do
                if [ -r "$proc/pressure/$resource" ]; then
                    echo "    pressure $resource: `tr '\n' ' ' < "$proc/pressure/$resource" 2>/dev/null`"
                fi
            done
            # a test that exceeds its limit on a machine whose CPUs were contended for most of the last five minutes
            # (the "some" line of the CPU pressure: a task was waiting for a CPU for half of the time or more) was
            # probably starved, not hung: its threads sleep in the kernel and its children keep ending (qore#7353)
            if [ "$1" = "at its time limit" ] && [ -r "$proc/pressure/cpu" ]; then
                starved=`awk '$1 == "some" { for (i = 2; i <= NF; ++i) if ($i ~ /^avg300=/) {
                        v = substr($i, 8) + 0; if (v >= 50) { printf "%s", substr($i, 8); exit } } }' \
                    "$proc/pressure/cpu" 2>/dev/null`
                if [ -n "$starved" ]; then
                    echo "    the machine was CPU-starved while the test ran (a task waited for a CPU ${starved}% of the" \
                        "last 5 minutes): this timeout is probably not a hang; run the test alone, run fewer jobs at" \
                        "once, or raise TEST_TIMEOUT"
                fi
            fi
            # the test's own cgroup (v2: the "0::<path>" line), which is /sys/fs/cgroup itself in a container's cgroup
            # namespace
            cgroup=$QORE_TEST_CGROUP
            if [ -z "$cgroup" ]; then
                cgroup=/sys/fs/cgroup`awk -F: '$1 == "0" { print $3; exit }' "$proc/${real_test_pid:-$test_pid}/cgroup" 2>/dev/null`
            fi
            for file in cpu.stat memory.events; do
                if [ -r "$cgroup/$file" ]; then
                    echo "    cgroup $file: `tr '\n' ' ' < "$cgroup/$file" 2>/dev/null`"
                fi
            done
            return 0
        }

        # The watchdog's own process ID (a subshell's $$ is the runner's), for watchdog_check_test(): its parent is the
        # runner's shell while that shell runs; "sh -c" is its child, as a command substitution would run it in one more
        # subshell
        watchdog_self=""
        if sh -c 'echo $PPID' > "$TEST_EVENT_DIR/watchdog-self" 2>/dev/null; then
            read -r watchdog_self < "$TEST_EVENT_DIR/watchdog-self"
        fi
        rm -f "$TEST_EVENT_DIR/watchdog-self"

        # Returns 0 if the test is still our runner shell's live test (without ever reading /proc/*/environ or ps -E).
        # If the runner shell was killed with SIGKILL, the per-test helper terminates the test via PR_SET_PDEATHSIG
        # (Linux) or kqueue NOTE_EXIT (macOS), so an orphaned watchdog never signals a recycled PID.
        watchdog_check_test() {
            if [ -n "$watchdog_self" ] && test_is_shell_child $watchdog_self && test_is_shell_child $test_pid; then
                if [ "$TEST_HELPER_TOOL" != python3 ] || [ "$real_test_pid" = "$test_pid" ] \
                        || test_is_shell_child "$real_test_pid" "$test_pid"; then
                    return 0
                fi
            fi
            echo "*** process ${real_test_pid:-$test_pid} is no longer the test: nothing is sent to it ***"
            exit $status
        }

        # Sends the given signal to the test, after the message given, if any, once watchdog_check_test() has passed
        watchdog_signal() {
            watchdog_check_test
            if [ -n "$2" ]; then
                echo "$2"
            fi
            kill -$1 ${real_test_pid:-$test_pid} 2>/dev/null
        }

        watchdog_wait $limit exit
        # the test has ended, or the read failed before the time limit: the test is not ended for that (an
        # interrupted run stops the watchdog with "exit" too, in this phase or any later one; see runner_signaled())
        if [ $? -ne 1 ]; then
            exit $status
        fi
        status=$((status | 1))
        real_test_pid=`watchdog_real_pid`
        # the message printed with the timeout signal, if it is not sent after SIGUSR1
        timeout_message=""
        watchdog_check_test
        if [ -n "$TEST_EVENT_DIR" ]; then
            : > "$TEST_EVENT_DIR/timed-out"
        fi
        print_test_threads "at its time limit"
        if [ "$TEST_HELPER_TOOL" = python3 ] && [ "$real_test_pid" != "$test_pid" ]; then
            capture_descendant_stacks $real_test_pid $test_pid
        else
            capture_descendant_stacks $real_test_pid
        fi
        if [ $TEST_SIGNALS_ENABLED -eq 0 ]; then
            timeout_message="*** the test exceeded its ${limit}s limit: SIG$TEST_TIMEOUT_SIGNAL sent (signal handling is \
disabled) ***"
        elif usr1_cannot_end_test; then
            watchdog_signal USR1 \
                "*** the test exceeded its ${limit}s limit: SIGUSR1 sent for the call stacks of its threads ***"
            if watchdog_wait $TEST_STACK_DUMP_WAIT dumped exit && watchdog_got exit; then
                exit $status
            fi
            # again after the wait for the call stacks, so that the CPU time each thread used meanwhile shows
            print_test_threads "before SIG$TEST_TIMEOUT_SIGNAL"
        else
            timeout_message="*** the test exceeded its ${limit}s limit: SIG$TEST_TIMEOUT_SIGNAL sent at once, as it \
does not handle SIGUSR1, which would end it without its call stacks or a core dump ***"
        fi
        watchdog_signal $TEST_TIMEOUT_SIGNAL "$timeout_message"
        if ! watchdog_wait 60 exit; then
            watchdog_signal KILL
        fi
        exit $status
    ) &
    watchdog_pid=$!
    watchdog_starting=0
    wait $test_pid
    WATCHDOG_TEST_EXIT=$?
    TEST_PID=`resolve_real_test_pid "$test_pid"`
    test_pid=""
    echo exit >&4
    wait $watchdog_pid
    watchdog_rc=$?
    watchdog_pid=""
    exec 4>&-
    rm -f "$TEST_EVENT_FIFO"
    case $watchdog_rc in
        0) ;;
        1) WATCHDOG_TIMED_OUT=1 ;;
        2) WATCHDOG_ERROR=1 ;;
        3) WATCHDOG_TIMED_OUT=1; WATCHDOG_ERROR=1 ;;
        *)
            WATCHDOG_ERROR=1
            watchdog_message "*** WATCHDOG ERROR: the watchdog ended with exit code $watchdog_rc ***"
            ;;
    esac
    # The test exceeded its time limit, and the watchdog has ended it (SIGUSR1 for its call stacks, then SIGABRT): the
    # processes it started are ended too, as nothing else would end them.  When the per-test helper ran, it already
    # ended the test's group before reaping the test process; do not signal TEST_PID after it has been reaped.
    if [ $WATCHDOG_TIMED_OUT -eq 1 ] && [ "$TEST_HELPER_TOOL" != python3 ]; then
        end_test_group $TEST_PID
    fi
    test_group=""
    if [ $WATCHDOG_TIMED_OUT -eq 1 ]; then
        return 124
    fi
    return $WATCHDOG_TEST_EXIT
}

# Removes a temporary directory of a test (the argument), also with entries that the test made unwritable; returns
# non-zero if it is still there
remove_test_tmpdir() {
    if [ ! -e "$1" ]; then
        return 0
    fi
    chmod -R u+rwx "$1" 2>/dev/null
    rm -rf "$1" 2>/dev/null
    [ ! -e "$1" ]
}

# Returns success if the test (the argument) is listed in TMP_LEAK_KNOWN_FILE: it still leaves files in its temporary
# directory, which is reported but does not fail it (qore#7823)
is_known_tmp_leak() {
    [ -f "$TMP_LEAK_KNOWN_FILE" ] || return 1
    known_test=`printf '%s\n' "$1" | sed 's|^\./||'`
    grep -v '^[	 ]*#' "$TMP_LEAK_KNOWN_FILE" | grep -qxF "$known_test"
}

# Reports and removes what a test left in its temporary directory (TEST_TMPDIR, see run_test()), after the processes
# it left running have been ended; with QORE_TEST_TMP_LEAKS=fail, a test that passed fails for it, unless it is listed
# in TMP_LEAK_KNOWN_FILE (qore#7817, qore#7823).  The caches that tools keep in TMPDIR (xcrun's on macOS, which the
# compiling tests run) are not the test's: they are removed without a report
check_test_tmpdir() {
    if [ -z "$TEST_TMPDIR" ] || [ ! -d "$TEST_TMPDIR" ]; then
        return
    fi
    # entries that the test made unreadable are listed too
    chmod -R u+rwx "$TEST_TMPDIR" 2>/dev/null
    tmp_left=`ls -A "$TEST_TMPDIR" 2>/dev/null | grep -v '^xcrun_db'`
    if [ -n "$tmp_left" ]; then
        tmp_count=`printf '%s\n' "$tmp_left" | wc -l | tr -d ' '`
        if [ "$QORE_TEST_TMP_LEAKS" = fail ] && is_known_tmp_leak "$test"; then
            echo "*** WARNING: the test left files in its temporary directory (TMPDIR; $tmp_count entries); it is" \
                "listed in $TMP_LEAK_KNOWN_FILE, so it does not fail; they are removed: ***"
        elif [ "$QORE_TEST_TMP_LEAKS" = fail ]; then
            echo "*** FAILURE: the test left files in its temporary directory (TMPDIR; $tmp_count entries); they are removed: ***"
            if [ $test_exit -eq 0 ]; then
                test_exit=1
            fi
        else
            echo "*** WARNING: the test left files in its temporary directory (TMPDIR; $tmp_count entries); they are" \
                "removed (qore#7817): ***"
        fi
        printf '%s\n' "$tmp_left" | head -20 | sed 's/^/  /'
        if [ "$tmp_count" -gt 20 ]; then
            echo "  ..."
        fi
    fi
    if ! remove_test_tmpdir "$TEST_TMPDIR"; then
        echo "*** WARNING: the temporary directory of the test cannot be removed: $TEST_TMPDIR ***"
    fi
}

# Reports the core of a process that the current test started, with its stacks, for a test that ended by itself (the
# core of a test that crashed or exceeded its time limit is read where that is reported), and fails a test that passed:
# a program that crashes at its end can have done its work before, and a test that checks only the work, or the status
# of a pipeline, does not see the crash.  A test that lets a process crash on purpose starts it with "ulimit -c 0"
check_child_core() {
    TEST_CHILD_CORE=""
    if [ $WATCHDOG_TIMED_OUT -eq 1 ] || [ $test_exit -ge 124 ]; then
        return
    fi
    find_test_core
    if [ -z "$CORE_FILE" ]; then
        return
    fi
    TEST_CHILD_CORE=$CORE_FILE
    echo "*** FAILURE: a process that the test started crashed; its core dump: $CORE_FILE ***"
    if [ $test_exit -eq 0 ]; then
        test_exit=1
    fi
    BT_FILE="$CORE_DIR/backtrace-`test_artifact_name "$test"`-child.txt"
    # the program can be another one than qore, and the test can have removed it
    if command -v gdb > /dev/null 2>&1; then
        CHILD_PROGRAM=$(core_program "$CORE_FILE")
        if [ -n "$CHILD_PROGRAM" ]; then
            echo "*** the program that crashed: $CHILD_PROGRAM ***"
            run_debugger $DEBUGGER_TIMEOUT gdb -batch -ex "bt" -ex "thread apply all bt" "$CHILD_PROGRAM" \
                -c "$CORE_FILE" > "$BT_FILE" 2>&1
        else
            echo "*** the program that crashed is not found, so its stacks can lack the names of functions ***"
            run_debugger $DEBUGGER_TIMEOUT gdb -batch -ex "bt" -ex "thread apply all bt" -c "$CORE_FILE" \
                > "$BT_FILE" 2>&1
        fi
        head -200 "$BT_FILE"
    elif command -v lldb > /dev/null 2>&1; then
        run_debugger $DEBUGGER_TIMEOUT lldb --batch -o "thread backtrace" -o "thread backtrace all" \
            -c "$CORE_FILE" > "$BT_FILE" 2>&1
        head -200 "$BT_FILE"
        # as for the core of a test on the macOS CI machine: it holds the whole address space
        if [ -n "$CI" ]; then
            rm -f "$CORE_FILE"
            return
        fi
    fi
    # kept with the artifacts of the job
    case "$CORE_FILE" in
        "$CORE_DIR"/*|"$CORE_DIR_ABS"/*) ;;
        *) cp "$CORE_FILE" "$CORE_DIR/" 2>/dev/null && rm -f "$CORE_FILE" || true ;;
    esac
}

# Prints the header of a test (the arguments: the test and its number)
print_test_header() {
    if [ $PRINT_TEXT -eq 1 ]; then
        echo "====================================="
        echo "Running test ($2/$TEST_COUNT): $1"
        echo "-------------------------------------"
        echo "cmdline: $QORE $QORE_TEST_OPTS $1 $TEST_OUTPUT_FORMAT"
        echo "-------------------------------------"
    fi
}

# Prints the footer of a test (the arguments: the test and the seconds it took)
print_test_footer() {
    if [ $PRINT_TEXT -eq 1 ]; then
        # read by update-test-durations.py
        echo "Test time: $1: $2s"
        # the memory that the processes of the job need then ("anon", without the file cache that the peak counts too)
        if [ -n "$QORE_TEST_CGROUP" ] && read -r anon_name anon < "$QORE_TEST_CGROUP/memory.stat" \
                && [ "$anon_name" = anon ] && [ "$anon" -ge 0 ]; then
            echo "Memory of the job after the test: anon $((anon / 1048576)) MiB"
        fi 2>/dev/null
        echo "-------------------------------------"
        echo
    fi
}

# Runs a test (the arguments: the test and its number), with its diagnostics when it fails; sets test_exit to the
# result: 0 if it passed.  The output of the test goes to stdout, or to TEST_LOG if set, which is then printed.
run_test() {
    test=$1
    i=$2
    # the test's own budget, if it declares one
    THIS_TEST_TIMEOUT=`sed -n 's/^[	 ]*#[	 ]*test-timeout:[	 ]*\([0-9][0-9]*\).*/\1/p' "$test" 2>/dev/null | head -1`
    if [ -z "$THIS_TEST_TIMEOUT" ]; then
        THIS_TEST_TIMEOUT=$TEST_TIMEOUT
    fi

    list_test_cores > "$TEST_CORES_BEFORE"
    touch "$TEST_START_MARKER"
    # given to the test, and so inherited by every process it starts, but not to the helpers that time it (see
    # find_test_survivors())
    if [ -n "${3:-}" ]; then
        TEST_PROCESS_MARK="$$.$((i + TEST_COUNT))"
    else
        TEST_PROCESS_MARK="$$.$i"
    fi
    TEST_ENV="env QORE_TEST_PROCESS_MARK=$TEST_PROCESS_MARK"
    if [ -n "$TEST_STRICT_CTYPE_SO" ]; then
        TEST_ENV="$TEST_ENV LD_PRELOAD=${TEST_STRICT_CTYPE_SO}${LD_PRELOAD:+:${LD_PRELOAD}}"
    fi
    # with QORE_TEST_TMP_LEAKS, the test's own temporary directory, given to it as TMPDIR (which tmp_location(),
    # TmpDir, TmpFile and mktemp use): it is in the directory of the test's events, which is the test's own in a
    # parallel run, so tests running beside each other do not share it, and what the test leaves in it is reported
    # after it (see check_test_tmpdir()).  The AOT batch memory ledger stays in the runner's temporary directory
    # (QORE_AOT_MEMORY_LEDGER_DIR), so that the batch compiles of tests running beside each other still share their
    # memory admission (qore#7823).  A test that makes UNIX sockets makes them in a short directory (TestSocketDir), as
    # the deeper TMPDIR would lengthen their paths (at most 104 bytes on macOS)
    TEST_TMPDIR=""
    if [ -n "$QORE_TEST_TMP_LEAKS" ] && [ -n "$TEST_EVENT_DIR" ]; then
        test_tmp_name=${3:+tmp-retry}
        test_tmp_name=${test_tmp_name:-tmp}
        remove_test_tmpdir "$TEST_EVENT_DIR/$test_tmp_name"
        if mkdir "$TEST_EVENT_DIR/$test_tmp_name"; then
            TEST_TMPDIR="$TEST_EVENT_DIR/$test_tmp_name"
            TEST_ENV="$TEST_ENV TMPDIR=$TEST_TMPDIR QORE_AOT_MEMORY_LEDGER_DIR=${QORE_AOT_MEMORY_LEDGER_DIR:-${TMPDIR:-/tmp}}"
            # Tests using the same database without a private schema must lock the same file, even across
            # runner invocations. Keep the host lock in the original shared temporary directory (#9122).
            TEST_ENV="$TEST_ENV QORE_TEST_LOCK_DIR=${QORE_TEST_LOCK_DIR:-${TMPDIR:-/tmp}}"
        else
            echo "*** WARNING: no temporary directory of its own for the test: $TEST_EVENT_DIR/$test_tmp_name ***"
        fi
    fi
    # set by run_with_watchdog()
    WATCHDOG_TEST_EXIT=""
    WATCHDOG_TIMED_OUT=0
    WATCHDOG_ERROR=0
    TEST_PID=""
    PLAIN_TIMEOUT=0
    # a parallel run writes the output of the test to its log (TEST_LOG), which is printed when the test has ended;
    # it is opened for appending, as the watchdog appends its messages to it too
    TEST_LOG_REDIRECT=""
    if [ -n "$TEST_LOG" ]; then
        : > "$TEST_LOG"
        TEST_LOG_REDIRECT='>> "$TEST_LOG" 2>&1'
    fi
    if [ $MEASURE_TIME -eq 1 ]; then
        if [ -n "$TIMEOUT_CMD" ]; then
            PLAIN_TIMEOUT=1
            if [ $TIME_KEYWORD -eq 1 ]; then
                eval $TIME_CMD $TIMEOUT_CMD $TIMEOUT_SIGNAL_OPTS $THIS_TEST_TIMEOUT $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT $TEST_LOG_REDIRECT
            else
                eval $TIMEOUT_CMD $TIMEOUT_SIGNAL_OPTS $THIS_TEST_TIMEOUT $TIME_CMD $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT $TEST_LOG_REDIRECT
            fi
        else
            eval $TIME_CMD $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT $TEST_LOG_REDIRECT
        fi
    else
        if [ -n "$TIMEOUT_CMD" ]; then
            run_with_watchdog $THIS_TEST_TIMEOUT $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT
        elif [ -n "$TEST_LOG" ]; then
            $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT >> "$TEST_LOG" 2>&1
        else
            $TEST_ENV $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT
        fi
    fi
    test_exit=$?
    test_command_exit=$test_exit
    if [ -n "$TEST_LOG" ]; then
        cat "$TEST_LOG"
    fi

    # A test must end every process it starts: one still running keeps the output of the tests open, so that a CI job
    # running them does not end until its time limit, and it can interfere with the tests that follow.
    # When the per-test helper ran, it already listed, killed, and reaped all non-excused survivors before exiting
    # (note: timed runs (-t / MEASURE_TIME=1) bypass run_with_watchdog() and the per-test helper; their check is weaker).
    TEST_LEFTOVERS=""
    TEST_LEFTOVER_LINES=""
    print_helper_excused
    if [ "$TEST_HELPER_TOOL" = python3 ] && [ $PLAIN_TIMEOUT -eq 0 ] && [ $MEASURE_TIME -eq 0 ] && [ -n "$TIMEOUT_CMD" ]; then
        if [ -n "$TEST_EVENT_DIR" ] && [ ! -s "$TEST_EVENT_DIR/helper-done" ]; then
            TEST_LEFTOVERS=helper-killed
            echo "*** FAILURE: the per-test helper did not finish cleanup (it was killed or aborted); processes the test started may still be running ***"
            if [ $test_exit -eq 0 ]; then
                test_exit=1
            fi
        fi
        if [ -n "$TEST_EVENT_DIR" ] && [ -s "$TEST_EVENT_DIR/survivors" ]; then
            TEST_LEFTOVERS=helper
            echo "*** FAILURE: the test left processes running; they are killed: ***"
            cat "$TEST_EVENT_DIR/survivors"
            if [ $test_exit -eq 0 ]; then
                test_exit=1
            fi
        fi
        if [ -n "$TEST_EVENT_DIR" ]; then
            rm -f "$TEST_EVENT_DIR/survivors" "$TEST_EVENT_DIR/test-pid" "$TEST_EVENT_DIR/timed-out" \
                "$TEST_EVENT_DIR/helper-done"
        fi
    else
        find_test_survivors "$TEST_PROCESS_MARK"
        TEST_SURVIVOR_STATES=""
        if [ -n "$TEST_SURVIVORS" ]; then
            TEST_SURVIVOR_STATES=`qore_ci_running_processes $TEST_SURVIVORS`
        fi
        while read -r kind pid cmd; do
            case "$kind" in
                watcher)
                    kill -KILL $pid 2>/dev/null
                    ;;
                running)
                    TEST_LEFTOVERS="$TEST_LEFTOVERS $pid"
                    TEST_LEFTOVER_LINES="$TEST_LEFTOVER_LINES  `format_owned_process "$pid"`
"
                    ;;
            esac
        done <<EOF
$TEST_SURVIVOR_STATES
EOF
        if [ -n "$TEST_LEFTOVERS" ]; then
            echo "*** FAILURE: the test left processes running; they are killed: ***"
            printf '%s' "$TEST_LEFTOVER_LINES"
            kill -KILL $TEST_LEFTOVERS 2>/dev/null
            if [ $test_exit -eq 0 ]; then
                test_exit=1
            fi
        fi
    fi

    # A process that the test started has crashed, also when the test did not check how it ended.  Its program can be
    # in the temporary directory of the test, so this comes before the directory is removed
    check_child_core

    # A test removes the files it creates (in its own TmpDir or make_tmp_dir()), also when it fails: what it leaves in
    # its temporary directory is reported, after its own output, and removed (qore#7817)
    check_test_tmpdir

    # The watchdog failed: the test's result is its own, but the run fails as a harness error, so that the failure is
    # not lost
    if [ $WATCHDOG_ERROR -eq 1 ]; then
        echo "*** WATCHDOG ERROR: run_tests.sh could not watch the test as it should (see above); the test's result" \
            "is its own, but the run fails ***"
    fi

    # Only the watchdog knows whether its deadline expired. The plain timeout command used by -t and
    # the FIFO fallback can return its child's status, including the same 124 or 143 it uses for a timeout.
    inspect_timeout_core=0
    if [ $WATCHDOG_TIMED_OUT -eq 1 ]; then
        if [ "$WATCHDOG_TEST_EXIT" -gt 128 ]; then
            echo "TIMEOUT: test exceeded ${THIS_TEST_TIMEOUT}s limit (it was ended by signal" \
                "`expr $WATCHDOG_TEST_EXIT - 128`)"
        else
            echo "TIMEOUT: test exceeded ${THIS_TEST_TIMEOUT}s limit"
        fi
        inspect_timeout_core=1
    elif [ $test_exit -eq 124 ] || [ $test_exit -eq 143 ]; then
        if [ $PLAIN_TIMEOUT -eq 1 ]; then
            echo "The timeout command returned status $test_exit (limit ${THIS_TEST_TIMEOUT}s; expiry unconfirmed)"
            if [ -n "$TIMEOUT_SIGNAL_OPTS" ]; then
                inspect_timeout_core=1
            fi
        elif [ $test_exit -eq 143 ]; then
            echo "TEST EXIT: status 143 (128 + SIGTERM); no watchdog deadline expired"
        else
            echo "TEST EXIT: status 124; no watchdog deadline expired"
        fi
    fi

    if [ $inspect_timeout_core -eq 1 ] && command -v gdb > /dev/null 2>&1; then
        find_test_core
        TIMEOUT_CORE=$CORE_FILE
        if [ -n "$TIMEOUT_CORE" ]; then
            echo "*** Core dump of the test: $TIMEOUT_CORE - extracting the stacks of its threads ***"
            BT_FILE="$CORE_DIR/backtrace-`test_artifact_name "$test"`-timeout.txt"
            run_debugger $DEBUGGER_TIMEOUT gdb -batch -ex "thread apply all bt" -ex "quit" "$QORE" \
                "$TIMEOUT_CORE" > "$BT_FILE" 2>&1
            head -500 "$BT_FILE"
        fi
    fi

    if [ $test_exit -ne 0 ]; then
        # SIGTERM is a termination request. Rerunning the test under a debugger would discard the original event.
        if [ $test_exit -gt 128 ] && [ $test_exit -ne 143 ]; then
            SIG_NUM=`expr $test_exit - 128`
            echo "*** CRASH: test killed by signal $SIG_NUM (exit code $test_exit) ***"
            find_test_core
            TEST_ARTIFACT_NAME=$(test_artifact_name "$test")
            if [ -n "$CORE_FILE" ] && command -v gdb > /dev/null 2>&1; then
                echo "*** Core dump found: $CORE_FILE - extracting backtrace ***"
                BT_FILE="$CORE_DIR/backtrace-${TEST_ARTIFACT_NAME}.txt"
                # Write the whole backtrace to the file first, then show the head of the file: piping
                # gdb through "tee | head" makes head close the pipe after its limit, and the
                # resulting SIGPIPE kills tee and gdb, so the saved artifact is truncated too.  The
                # crashing thread is printed LAST by "thread apply all bt", so it is exactly what
                # such a truncation loses; dump it first so it survives both the file and the head.
                run_debugger $DEBUGGER_TIMEOUT gdb -batch -ex "bt full" -ex "thread apply all bt full" -ex "quit" \
                    "$QORE" "$CORE_FILE" > "$BT_FILE" 2>&1
                head -500 "$BT_FILE"
                # Move core to artifact directory for CI collection (don't delete)
                case "$CORE_FILE" in
                    "$CORE_DIR"/*|"$CORE_DIR_ABS"/*) ;;
                    *) cp "$CORE_FILE" "$CORE_DIR/" 2>/dev/null && rm -f "$CORE_FILE" || true ;;
                esac
            elif [ -n "$CORE_FILE" ] && command -v lldb > /dev/null 2>&1; then
                echo "*** Core dump found: $CORE_FILE - extracting backtrace ***"
                BT_FILE="$CORE_DIR/backtrace-${TEST_ARTIFACT_NAME}.txt"
                # the crashing thread first, as the head of the file is what the log shows
                run_debugger $DEBUGGER_TIMEOUT lldb --batch -c "$CORE_FILE" "$QORE" -o "thread backtrace" \
                    -o "thread backtrace all" > "$BT_FILE" 2>&1
                head -500 "$BT_FILE"
                # a macOS core holds the whole address space (gigabytes); the macOS CI machine cannot upload
                # artifacts, and a few cores would fill its disk
                if [ -n "$CI" ]; then
                    rm -f "$CORE_FILE"
                fi
            elif command -v gdb > /dev/null 2>&1; then
                echo "*** No core dump found; re-running under gdb to try to capture backtrace ***"
                BT_FILE="$CORE_DIR/backtrace-${TEST_ARTIFACT_NAME}.txt"
                # Filter out thread creation/exit noise (both glibc [New Thread] and musl [New LWP] formats)
                # the test runs again under the debugger: its own time limit and the debugger's bound
                run_debugger `expr $THIS_TEST_TIMEOUT + $DEBUGGER_TIMEOUT` \
                    gdb -batch -ex run -ex "bt full" -ex "thread apply all bt full" -ex quit \
                    --args $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT 2>&1 \
                    | grep -v '^\[New Thread\|^\[Thread.*exited\]\|^\[New LWP\|^\[LWP.*exited\]\|^\[Detaching' \
                    > "$BT_FILE"
                head -500 "$BT_FILE"
            elif command -v lldb > /dev/null 2>&1; then
                # macOS: no gdb and no core files by default; the crash report names the reason for a
                # SIGABRT raised without a message (e.g. a libpthread or malloc integrity check)
                if [ -d "$HOME/Library/Logs/DiagnosticReports" ]; then
                    REPORT=$(ls -t "$HOME"/Library/Logs/DiagnosticReports/qore*.ips 2>/dev/null | head -1)
                    # the newest report of the test's process: other qore processes, and tests that run at the same
                    # time, write reports there too (qore#6893); the newest report is taken only when the test's
                    # process ID is not known
                    if [ -n "$TEST_PID" ]; then
                        REPORT=$(ls -t "$HOME"/Library/Logs/DiagnosticReports/qore*.ips 2>/dev/null \
                            | while read -r r; do if grep -q "\"pid\" *: *$TEST_PID," "$r"; then echo "$r"; break; fi; done)
                    fi
                    # BSD stat: GNU coreutils may be first in PATH; only a report written just now belongs to this test
                    if [ -n "$REPORT" ] && [ $(( $(date +%s) - $(/usr/bin/stat -f %m "$REPORT") )) -lt 120 ]; then
                        echo "*** Crash report: $REPORT ***"
                        head -200 "$REPORT"
                        cp "$REPORT" "$CORE_DIR/" 2>/dev/null || true
                    fi
                fi
                echo "*** No core dump found; re-running under lldb to try to capture backtrace ***"
                BT_FILE="$CORE_DIR/backtrace-${TEST_ARTIFACT_NAME}.txt"
                LLDB=lldb
                # a non-interactive session cannot get permission to debug a process, which root does not
                # need; only on disposable CI machines, as the test is then run as root
                if [ -n "$CI" ] && sudo -n true 2>/dev/null; then
                    LLDB="sudo -n -E lldb"
                fi
                # the test runs again under the debugger: its own time limit and the debugger's bound
                run_debugger `expr $THIS_TEST_TIMEOUT + $DEBUGGER_TIMEOUT` \
                    $LLDB --batch -o run -k "thread backtrace all" -k quit \
                    -- $QORE $QORE_TEST_OPTS $test $TEST_OUTPUT_FORMAT > "$BT_FILE" 2>&1
                head -500 "$BT_FILE"
            else
                echo "*** No core dump found and neither gdb nor lldb is available ***"
            fi
        fi
    fi

}

# Only inspect the successful attempt, after the watchdog and process checks. A failure here must not trigger a
# flaky retry. A worker records the headers in its own directory, and the parent collects them before removing it.
check_unhandled_exceptions() {
    [ "$QORE_TEST_UNHANDLED" != off ] && [ "$test_exit" -eq 0 ] && [ "$WATCHDOG_ERROR" -eq 0 ] || return 0
    if [ -n "$TEST_LOG" ]; then
        set -- "$TEST_LOG"
    else
        set -- "$TEST_EVENT_DIR/out" "$TEST_EVENT_DIR/err"
    fi
    report_path=$test
    case "$test" in
        /*)
            # macOS can spell the same working directory /var/... and /private/var/... .
            if report_dir=$(CDPATH= cd -P "${test%/*}" && pwd -P); then
                report_path=$report_dir/${test##*/}
                report_path=${report_path#"$(pwd -P)"/}
            fi
            ;;
    esac
    LC_ALL=C awk -F '\t' -v path="${report_path#./}" '
        FILENAME == ARGV[1] {
            if ($1 == path && $2 != "" && $3 ~ /[^[:space:]]/) {
                patterns[++n] = $2
                codes[n] = $4
                limits[n] = $5
            }
            next
        }
        # The code follows the header on the same stream. Never match against a description or another stream.
        function check_header(line,    j) {
            sub(/^[[]caller Program [0-9]+[]] /, "", line)
            sub(/:.*/, "", line)
            for (j = 1; j <= n; ++j) {
                if (header !~ patterns[j]) continue
                if (codes[j] == "") return
                if (line == codes[j] && (limits[j] == "*" || ++seen[j] <= limits[j] + 0)) return
            }
            print path ": " header
        }
        header != "" {
            check_header(FNR == 1 ? "" : $0)
            header = ""
        }
        /unhandled QORE (System|User) exception([^[:alnum:]_]|$)/ { header = $0 }
        END { if (header != "") check_header("") }
    ' "$UNHANDLED_KNOWN_FILE" "$@" > "$TEST_EVENT_DIR/unhandled" || {
        echo "*** Could not check the output of $test for unhandled exceptions ***" >&2
        if [ "$QORE_TEST_UNHANDLED" = fail ]; then
            test_exit=1
        fi
    }
    if [ -s "$TEST_EVENT_DIR/unhandled" ] && [ "$QORE_TEST_UNHANDLED" = fail ]; then
        test_exit=1
    fi
}

collect_unhandled_exceptions() {
    if [ -s "$1/unhandled" ]; then
        cat "$1/unhandled" >> "$UNHANDLED_SUMMARY"
    fi
}

# Once all writers are gone, let tee finish even if the terminal has stopped reading.  Inspect ONLY descendants of
# this runner shell (never foreign /proc/*/fd entries).
capture_is_held() {
    [ -d /proc/self/fd ] || return 0
    for c_pid in `runner_descendants "$RUNNER_SHELL_PID"`; do
        case " $1 $2 " in
            *" $c_pid "*) continue ;;
        esac
        for c_fd in /proc/$c_pid/fd/*; do
            c_tgt=`readlink "$c_fd" 2>/dev/null` || continue
            if [ "$c_tgt" = "$TEST_EVENT_DIR/stdout" ] || [ "$c_tgt" = "$TEST_EVENT_DIR/stderr" ]; then
                return 0
            fi
        done
    done
    return 1
}

# Serial runs stream both channels while the test runs. A harness may need a line from the test before it
# lets the test proceed. Keep run_test in this shell (its signal traps need the test and watchdog PIDs).
run_test_attempt() {
    if [ -n "$TEST_LOG" ] || { [ "$QORE_TEST_UNHANDLED" = off ] && [ "$RETRY_ON_FAILURE" -ne 1 ]; }; then
        run_test "$@"
        return
    fi
    # A previous attempt can still have a writer open. Give each attempt its own pair of pipes.
    rm -f "$TEST_EVENT_DIR/stdout" "$TEST_EVENT_DIR/stderr" || exit 1
    mkfifo "$TEST_EVENT_DIR/stdout" "$TEST_EVENT_DIR/stderr" || exit 1
    # Callers merging both streams into a regular file should open it in append mode (>>log 2>&1).
    # On Linux the two tee processes can splice to the same offset and overwrite each other.
    (trap '' HUP INT TERM; exec tee "$TEST_EVENT_DIR/out") < "$TEST_EVENT_DIR/stdout" &
    out_pid=$!
    (trap '' HUP INT TERM; exec tee "$TEST_EVENT_DIR/err") < "$TEST_EVENT_DIR/stderr" >&2 &
    err_pid=$!
    run_test "$@" > "$TEST_EVENT_DIR/stdout" 2> "$TEST_EVENT_DIR/stderr"
    # Where /proc is unavailable a process the test left behind can still hold a writer.
    # Bound the drain on both streams, and only signal a reader that is still our child.
    drain_ticks=0
    for reader in "$out_pid" "$err_pid"; do
        while kill -0 "$reader" 2>/dev/null && test_is_shell_child "$reader"; do
            if [ "$drain_ticks" -ge 50 ]; then
                if capture_is_held "$out_pid" "$err_pid" && test_is_shell_child "$reader"; then
                    kill -KILL "$reader" 2>/dev/null
                fi
                break
            fi
            sleep 0.1
            drain_ticks=$((drain_ticks + 1))
        done
        if ! wait "$reader"; then
            echo "*** Could not finish capturing output for $test ***" >&2
            # Without /proc we cannot tell a slow terminal from a leaked writer.
            if [ "$test_exit" -eq 0 ] && { [ -d /proc/self/fd ] || [ "$QORE_TEST_UNHANDLED" = fail ]; }; then
                test_exit=1
            fi
        fi
    done
}

retry_output_has_memory_finding() {
    LC_ALL=C grep -Eq \
        'AddressSanitizer|ThreadSanitizer|LeakSanitizer|MEMORY|[Vv][Aa][Ll][Gg][Rr][Ii][Nn][Dd]|Assertion .* failed|Assertion failed:|ASSERTION-ERROR|Actual: 13[4-9]([^0-9]|$)' \
        "$@" 2>/dev/null
}

# Returns 0 if the test file or any relative .qc/.qr/.q/.ql file it references (transitively) matches
# NEVER_RETRY_PATTERNS, cannot be read, or if grep fails (exit >= 2). Only grep exit 1 on every checked file
# allows a retry (returns 1).
retry_file_matches_never_retry() {
    _nr_root="$1"
    # A missing/empty pattern list or unreadable test file fails closed (no retry).
    if [ -z "$NEVER_RETRY_PATTERNS" ] || [ ! -s "$NEVER_RETRY_PATTERNS" ] || [ ! -r "$_nr_root" ]; then
        return 0
    fi
    _nr_queue="$_nr_root"
    _nr_seen="
"
    while [ -n "$_nr_queue" ]; do
        _nr_cur="${_nr_queue%%
*}"
        if [ "$_nr_cur" = "$_nr_queue" ]; then
            _nr_queue=""
        else
            _nr_queue="${_nr_queue#*
}"
        fi
        [ -z "$_nr_cur" ] && continue
        # one path for each file: a reference such as "./X.qm" would give a longer path each time it is followed, and
        # files that name each other would be read until the path is too long. A directory that is not there fails
        # closed, as an unreadable file does.
        _nr_dir=$(CDPATH= cd -- "$(dirname -- "$_nr_cur")" 2>/dev/null && pwd -P) || return 0
        _nr_cur="$_nr_dir/$(basename -- "$_nr_cur")"
        case "$_nr_seen" in
            *"
$_nr_cur
"*) continue ;;
        esac
        _nr_seen="${_nr_seen}${_nr_cur}
"
        if [ ! -r "$_nr_cur" ]; then
            return 0
        fi
        LC_ALL=C grep -Eq -f "$NEVER_RETRY_PATTERNS" "$_nr_cur" 2>/dev/null
        _nr_rc=$?
        # F2: only exit 1 (clean no-match) may be repeated; 0 (match) or >= 2 (grep error) blocks retry.
        if [ "$_nr_rc" -ne 1 ]; then
            return 0
        fi
        # F1: follow relative .qc/.qr/.q/.ql/.qm references anywhere on a line (including get_script_dir() + "/X.qr",
        # "${SCRIPT_DIR}/X.qr", and local .qm modules beside the test). Drop leading slashes and resolve relative to
        # the directory of the file that names it.
        _nr_refs=$(LC_ALL=C grep -Eo '[A-Za-z0-9_./-]+\.(qc|qr|q|ql|qm)([^A-Za-z0-9_]|$)' "$_nr_cur" 2>/dev/null \
            | sed -E 's/(\.(qc|qr|q|ql|qm))[^A-Za-z0-9_]?$/\1/; s|^/+||' | sort -u)
        if [ -n "$_nr_refs" ]; then
            _nr_old_ifs="$IFS"
            IFS='
'
            for _nr_ref in $_nr_refs; do
                IFS="$_nr_old_ifs"
                [ -z "$_nr_ref" ] && continue
                # Follow if the file exists relative to the referencing file, or if %include/%requires names it
                # (so an unreadable or broken named %include/%requires fails closed).
                _nr_target="$_nr_dir/$_nr_ref"
                if [ -e "$_nr_target" ] || grep -Eq "^[[:space:]]*%(include|requires)[[:space:]]+.*$_nr_ref" "$_nr_cur" 2>/dev/null; then
                    if [ -z "$_nr_queue" ]; then
                        _nr_queue="$_nr_target"
                    else
                        _nr_queue="${_nr_queue}
$_nr_target"
                    fi
                fi
            done
            IFS="$_nr_old_ifs"
        fi
    done
    return 1
}

run_test_with_retry() {
    flaky_issue=""
    retry_attempted=0
    run_test_attempt "$1" "$2"
    if [ "$RETRY_ON_FAILURE" -ne 1 ]; then
        return
    fi
    if [ "$test_exit" -ne 0 ] && [ -n "$RETRY_FAIL_DIR" ]; then
        : > "$RETRY_FAIL_DIR/$2"
    fi
    # Retry only ordinary failures; keep watchdog, timeout, signal, crash, leftover, core and cleanup-only failures visible.
    if [ "$test_command_exit" -eq 0 ] || [ "$test_command_exit" -ge 124 ] || [ "$WATCHDOG_ERROR" -ne 0 ] \
            || [ "$WATCHDOG_TIMED_OUT" -ne 0 ] \
            || [ -n "$TEST_LEFTOVERS" ] || [ -n "$TEST_CHILD_CORE" ]; then
        return
    fi
    # More than three failed files in a job indicates a common cause: stop retrying.
    if [ -n "$RETRY_FAIL_DIR" ]; then
        retry_failed_files=0
        for _rf in "$RETRY_FAIL_DIR"/*; do
            [ -e "$_rf" ] && retry_failed_files=`expr $retry_failed_files + 1`
        done
        if [ "$retry_failed_files" -gt 3 ]; then
            echo "not repeated: more than three files have failed in this job"
            return
        fi
    fi
    # Exclude security tests, unreadable test files, '# test-retry: never', and never-retry content patterns.
    retry_rel="${1#./}"
    case "$retry_rel" in
        examples/test/qore/security/*|*/examples/test/qore/security/*|qore/security/*)
            echo "not repeated: security test directory"
            return
            ;;
    esac
    if [ ! -r "$1" ]; then
        echo "not repeated: test file cannot be read"
        return
    fi
    if grep -q '^# test-retry: never\([[:space:]]\|$\)' "$1" 2>/dev/null; then
        echo "not repeated: marked # test-retry: never"
        return
    fi
    if [ -z "$NEVER_RETRY_PATTERNS" ]; then
        echo "not repeated: never-retry pattern list is missing or empty"
        return
    fi
    if retry_file_matches_never_retry "$1"; then
        echo "not repeated: sandbox, memory limits, rights, or sign-in"
        return
    fi
    # Exclude failures whose first-attempt output reports a memory/sanitizer finding or assertion failure.
    if [ -n "$TEST_LOG" ]; then
        if retry_output_has_memory_finding "$TEST_LOG"; then
            echo "not repeated: memory, sanitizer, or assertion finding in output"
            return
        fi
    else
        if retry_output_has_memory_finding "$TEST_EVENT_DIR/out" "$TEST_EVENT_DIR/err"; then
            echo "not repeated: memory, sanitizer, or assertion finding in output"
            return
        fi
    fi
    if [ -n "$FLAKY_RETRY_ENTRIES" ]; then
        flaky_issue=$(printf '%s\n' "$FLAKY_RETRY_ENTRIES" | awk -v path="$retry_rel" '$1 == path { print $2; exit }')
    fi
    retry_attempted=1
    if [ -n "$flaky_issue" ]; then
        echo "RETRY: $1 ($flaky_issue), first attempt exited $test_exit"
    else
        echo "RETRY: $1, first attempt exited $test_exit"
    fi
    run_test_attempt "$1" "$2" 2
}

# Counts the final result and records any retry, including when both attempts failed.
count_test_result() {
    if [ "${4:-0}" = 1 ]; then
        retry_label="$1"
        if [ -n "${5:-}" ]; then
            retry_label="$1 ($5)"
        fi
        if [ "$2" -eq 0 ] && [ "$3" -eq 0 ]; then
            FLAKY_RETRY_PASSED="$FLAKY_RETRY_PASSED$retry_label
"
        else
            FLAKY_RETRY_FAILED="$FLAKY_RETRY_FAILED$retry_label
"
        fi
    fi
    if [ "$2" -eq 0 ]; then
        PASSED_TEST_COUNT=`expr $PASSED_TEST_COUNT + 1`
    else
        FAILED_TEST_COUNT=`expr $FAILED_TEST_COUNT + 1`
        FAILED_TESTS="$FAILED_TESTS $1"
    fi
    if [ "$3" = 1 ]; then
        WATCHDOG_ERROR_TESTS="$WATCHDOG_ERROR_TESTS $1"
        WATCHDOG_ERROR_COUNT=`expr $WATCHDOG_ERROR_COUNT + 1`
        if [ "$2" -eq 0 ]; then
            WATCHDOG_ERROR_PASSED_COUNT=`expr $WATCHDOG_ERROR_PASSED_COUNT + 1`
        fi
    fi
}

# Runs the tests TEST_JOBS at a time (see TEST_JOBS above): the exclusive tests first, one by one, then the others,
# with at most one serial test at a time, each lane longest first by the durations of the tests (see plan_tests()).
# Each test runs in a background shell with a directory of its own (named by the test's number), and writes its output
# there; when the shell has ended, however it ended, the number of the test is written to a FIFO, and the runner, which
# reads the FIFO, prints the output and the result and starts the next test.
run_tests_parallel() {
    RUN_DIR=`mktemp -d "${TMPDIR:-/tmp}/qore-run-tests.XXXXXX"` || exit 1
    RUN_DIR=`cd "$RUN_DIR" && pwd -P`
    RUN_PIDS=""
    # a run that ends early (a signal or an error) ends its tests too
    trap 'stop_parallel_tests; remove_runner_files' 0
    trap 'parallel_runner_signaled HUP 1' HUP
    trap 'parallel_runner_signaled INT 2' INT
    trap 'parallel_runner_signaled TERM 15' TERM
    if ! mkfifo "$RUN_DIR/done"; then
        echo "ERROR: cannot make the FIFO of the parallel run in $RUN_DIR" >&2
        exit 1
    fi
    # opened for reading and writing, so that it never reaches its end while tests run
    exec 5<>"$RUN_DIR/done"

    # the lanes, longest first
    # "<number> <test>" lines
    TEST_ORDER=`plan_tests 1 order | awk -F '\t' '{ print $3 " " $4 }'`
    SERIAL_TESTS=`grep -l '^# test-parallel: serial' $TESTS 2>/dev/null`
    EXCLUSIVE_TESTS=`grep -l '^# test-parallel: exclusive' $TESTS 2>/dev/null`
    PENDING_FREE=""
    PENDING_SERIAL=""
    PENDING_EXCLUSIVE=""
    while read -r number test; do
        case "
$EXCLUSIVE_TESTS
" in
            *"
$test
"*) PENDING_EXCLUSIVE="$PENDING_EXCLUSIVE$number $test
"; continue ;;
        esac
        case "
$SERIAL_TESTS
" in
            *"
$test
"*) PENDING_SERIAL="$PENDING_SERIAL$number $test
"; continue ;;
        esac
        PENDING_FREE="$PENDING_FREE$number $test
"
    done <<EOF
$TEST_ORDER
EOF
    echo "Running $TEST_COUNT tests, $TEST_JOBS at a time ($(printf '%s' "$PENDING_SERIAL" | grep -c .) serial," \
        "$(printf '%s' "$PENDING_EXCLUSIVE" | grep -c .) exclusive)"
    echo

    # CI runs up to eight workers. When less than one more worker's budget is free, drain back to
    # the original four. Never wait for memory with no tests running to signal the completion FIFO.
    memory_start_limit=""
    if [ -n "$QORE_TEST_CGROUP" ] && [ -r "$QORE_TEST_CGROUP/memory.max" ] \
            && [ -r "$QORE_TEST_CGROUP/memory.current" ]; then
        read -r memory_max < "$QORE_TEST_CGROUP/memory.max" || memory_max=""
        case "$memory_max" in
            ""|*[!0-9]*) ;;
            *) memory_start_limit=$((memory_max - 1536 * 1048576)) ;;
        esac
    fi
    RUNNING=0
    SERIAL_RUNNING=0
    EXCLUSIVE_RUNNING=0
    DONE_COUNT=0
    while :; do
        # start the tests that can start
        while [ $RUNNING -lt $TEST_JOBS ] && [ $EXCLUSIVE_RUNNING -eq 0 ]; do
            if [ "$RUNNING" -ge 4 ] && [ -n "$memory_start_limit" ] \
                    && read -r used < "$QORE_TEST_CGROUP/memory.current" \
                    && [ "$used" -gt "$memory_start_limit" ] 2>/dev/null; then
                break
            fi
            next=""
            lane=""
            if [ -n "$PENDING_EXCLUSIVE" ]; then
                # alone: once the tests that run have ended
                if [ $RUNNING -eq 0 ]; then
                    next=${PENDING_EXCLUSIVE%%"
"*}
                    PENDING_EXCLUSIVE=${PENDING_EXCLUSIVE#*"
"}
                    lane=exclusive
                fi
            elif [ -n "$PENDING_SERIAL" ] && [ $SERIAL_RUNNING -eq 0 ]; then
                next=${PENDING_SERIAL%%"
"*}
                PENDING_SERIAL=${PENDING_SERIAL#*"
"}
                lane=serial
            elif [ -n "$PENDING_FREE" ]; then
                next=${PENDING_FREE%%"
"*}
                PENDING_FREE=${PENDING_FREE#*"
"}
                lane=free
            fi
            if [ -z "$next" ]; then
                break
            fi
            set -- $next
            number=$1
            next=$2
            dir="$RUN_DIR/$number"
            mkdir "$dir" || exit 1
            echo "$next" > "$dir/test"
            echo "$lane" > "$dir/lane"
            # The test runs in an inner shell, which writes its result, inside an outer one, which keeps the result
            # once the inner one has ended.  A reporter reads the standard output of the outer shell, a pipe that
            # nothing else holds, to its end, which comes when the outer shell has ended, however it ended (a shell
            # that is killed writes nothing), and then reports the test; so the runner never waits for a test that is
            # gone, and a test whose outer shell ended before it kept the result has none.  The test does not get the
            # FIFO.
            # The shells around the inner one ignore SIGHUP and SIGTERM, which a CI executor may send to every
            # process of the job: they end when the inner one has ended its test (see stop_parallel_tests()).
            (
                trap - 0 INT
                trap '' HUP TERM
                (
                    (
                        exec > "$dir/output" 2>&1 5>&-
                        # the test's own files (see find_test_core(), run_with_watchdog() and runner_signaled())
                        TEST_START_MARKER="$dir/start"
                        TEST_CORES_BEFORE="$dir/cores"
                        TEST_EVENT_DIR="$dir"
                        TEST_EVENT_FIFO="$dir/events"
                        TEST_LOG="$dir/log"
                        # SIGINT cannot be trapped here (a shell run in the background ignores it for good); the
                        # runner sends SIGTERM for it
                        trap 'runner_signaled HUP 1 job' HUP
                        trap 'runner_signaled TERM 15 job' TERM
                        # the process ID of this shell, for stop_parallel_tests(), once its traps are set; a run that is
                        # stopped before it is recorded is found here
                        sh -c 'echo $PPID' > "$dir/shell.new" && RUNNER_SHELL_PID=`cat "$dir/shell.new"` \
                            && mv "$dir/shell.new" "$dir/shell"
                        if [ -f "$RUN_DIR/stopped" ]; then
                            exit 143
                        fi
                        print_test_header "$next" $number
                        test_start=`date +%s`
                        test_exit=1
                        run_test_with_retry "$next" "$number"
                        print_test_footer "$next" `expr \`date +%s\` - $test_start`
                        check_unhandled_exceptions
                        rm -f "$dir/shell"
                        echo "$test_exit $WATCHDOG_ERROR $retry_attempted $flaky_issue" > "$dir/exit"
                    )
                    if [ -f "$dir/exit" ]; then
                        mv "$dir/exit" "$dir/result"
                    fi
                ) | {
                    cat > /dev/null
                    echo "$number" >&5
                }
            ) &
            RUN_PIDS="$RUN_PIDS $!"
            echo "$!" > "$dir/pid"
            RUNNING=`expr $RUNNING + 1`
            case $lane in
                serial) SERIAL_RUNNING=1 ;;
                exclusive) EXCLUSIVE_RUNNING=1 ;;
            esac
        done
        if [ $RUNNING -eq 0 ]; then
            break
        fi
        # the next test that ends
        if ! IFS= read -r number <&5; then
            echo "ERROR: the parallel run lost its FIFO" >&2
            exit 1
        fi
        dir="$RUN_DIR/$number"
        pid=`cat "$dir/pid"`
        wait $pid 2>/dev/null
        RUN_PIDS=`for p in $RUN_PIDS; do [ "$p" = "$pid" ] || echo $p; done`
        test=`cat "$dir/test"`
        result=""
        watchdog_error=0
        retry_attempted=0
        flaky_issue=""
        if [ -f "$dir/result" ]; then
            read -r result watchdog_error retry_attempted flaky_issue < "$dir/result"
        fi
        if [ -z "$result" ]; then
            result=1
            echo "*** the shell that ran $test ended without its result ***" >> "$dir/output"
        fi
        cat "$dir/output"
        collect_unhandled_exceptions "$dir"
        count_test_result "$test" "$result" "$watchdog_error" "$retry_attempted" "$flaky_issue"
        DONE_COUNT=`expr $DONE_COUNT + 1`
        case `cat "$dir/lane"` in
            serial) SERIAL_RUNNING=0 ;;
            exclusive) EXCLUSIVE_RUNNING=0 ;;
        esac
        rm -rf "$dir"
        RUNNING=`expr $RUNNING - 1`
    done
    exec 5>&-
    # the failed tests in the order of their names
    FAILED_TESTS=`for test in $FAILED_TESTS; do echo "$test"; done | sort`
    WATCHDOG_ERROR_TESTS=`for test in $WATCHDOG_ERROR_TESTS; do echo "$test"; done | sort`
}

# Ends the tests of a parallel run that still run, when it ends early: each one's shell is sent SIGTERM, which ends
# its test as runner_signaled() does in a run of one test at a time, within TEST_INTERRUPT_WAIT seconds, and the shells
# are waited for; a shell that has not recorded its process ID yet finds RUN_DIR/stopped when it does, and ends
# without starting its test.  Then the output of each one is printed, and the files of the run are removed.  A shell
# removes its process ID once its test has ended and before it ends, so that only a shell that runs is signalled; a
# process that took its ID in the instant between the check and the signal would get SIGTERM, never SIGKILL.
stop_parallel_tests() {
    if [ -z "$RUN_DIR" ]; then
        return
    fi
    : > "$RUN_DIR/stopped"
    for shell in "$RUN_DIR"/*/shell; do
        if [ -f "$shell" ]; then
            kill -TERM `cat "$shell"` 2>/dev/null
        fi
    done
    if [ -n "$RUN_PIDS" ]; then
        wait $RUN_PIDS 2>/dev/null
    fi
    RUN_PIDS=""
    for output in "$RUN_DIR"/*/output; do
        if [ -f "$output" ]; then
            cat "$output"
        fi
    done
    # also the temporary directories of the tests (QORE_TEST_TMP_LEAKS) with entries that a test made unwritable
    chmod -R u+rwx "$RUN_DIR" 2>/dev/null
    rm -rf "$RUN_DIR"
    RUN_DIR=""
}

# Ends a parallel run for a signal (the name and the number), as runner_signaled() ends a run of one test at a time
parallel_runner_signaled() {
    trap '' HUP INT TERM
    # the words are split as usual: the runner waits for the next test that ends with "IFS= read", and a trap that
    # interrupts it runs with that IFS in bash, where "wait $RUN_PIDS" was then a wait for one process with a name made
    # of all their IDs, which returned at once
    unset IFS
    stop_parallel_tests
    remove_runner_files
    trap - 0 $1
    kill -$1 $$
    # if the signal did not end the shell
    exit $((128 + $2))
}

# Run tests.
if [ "$TEST_JOBS" -le 1 ]; then
    TEST_LOG=""
    if [ "$QORE_TEST_UNHANDLED" != off ]; then
        TEST_OUTPUT_PIPES="$TEST_EVENT_DIR/stdout $TEST_EVENT_DIR/stderr"
        # A subshell sourcing this script has its parent's $$, but holds the FIFO itself during run_test.
        # Read with the shell builtin so the survivor check excludes that shell too.
        if [ -r /proc/self/stat ] && read -r runner_pid rest < /proc/self/stat; then
            RUN_TESTS_ANCESTORS="$RUN_TESTS_ANCESTORS $runner_pid"
            RUNNER_SHELL_PID=$runner_pid
        else
            RUNNER_SHELL_PID=$(sh -c 'echo "$PPID"')
        fi
    fi
    i=1
    for test in $TESTS; do
        print_test_header "$test" $i
        test_start=`date +%s`
        run_test_with_retry "$test" "$i"
        check_unhandled_exceptions
        collect_unhandled_exceptions "$TEST_EVENT_DIR"
        rm -f "$TEST_EVENT_DIR/unhandled"
        count_test_result "$test" "$test_exit" "$WATCHDOG_ERROR" "$retry_attempted" "$flaky_issue"
        print_test_footer "$test" `expr \`date +%s\` - $test_start`
        i=`expr $i + 1`
    done
else
    run_tests_parallel
fi

# Every test has a result: a run that lost one (a parallel run whose shell ended without writing it is counted as a
# failure) must not pass
if [ `expr $PASSED_TEST_COUNT + $FAILED_TEST_COUNT` -ne $TEST_COUNT ]; then
    echo "ERROR: $TEST_COUNT tests were selected, but $PASSED_TEST_COUNT passed and $FAILED_TEST_COUNT failed" >&2
    FAILED_TEST_COUNT=`expr $TEST_COUNT - $PASSED_TEST_COUNT`
    if [ $FAILED_TEST_COUNT -lt 1 ]; then
        FAILED_TEST_COUNT=1
    fi
fi

if [ "$PRINT_TEXT" -eq 1 ] && [ -s "$UNHANDLED_SUMMARY" ]; then
    echo "Unhandled Qore exceptions in tests that exited successfully:"
    LC_ALL=C sort "$UNHANDLED_SUMMARY"
fi

# Print test summary.
# A test whose watchdog failed fails the run as well, as a harness error
RUN_FAILURE_COUNT=`expr $FAILED_TEST_COUNT + $WATCHDOG_ERROR_PASSED_COUNT`
if [ $PRINT_TEXT -eq 1 ]; then
    TESTING_RESULT=""
    if [ $RUN_FAILURE_COUNT -eq 0 ]; then
        TESTING_RESULT="Success."
    else
        TESTING_RESULT="Failure."
    fi

    echo; echo "*************************************"
    echo "TESTING RESULT: $TESTING_RESULT"
    echo "Passed $PASSED_TEST_COUNT out of $TEST_COUNT tests. $FAILED_TEST_COUNT tests failed."

    if [ -n "$FLAKY_RETRY_PASSED" ]; then
        echo "Passed on the second attempt:"
        printf '%s' "$FLAKY_RETRY_PASSED" | LC_ALL=C sort
    fi
    if [ -n "$FLAKY_RETRY_FAILED" ]; then
        echo "Failed on the second attempt:"
        printf '%s' "$FLAKY_RETRY_FAILED" | LC_ALL=C sort
    fi
    if [ "$RETRY_ON_FAILURE" -eq 1 ] && [ -n "$RETRY_ARTIFACT_FILE" ]; then
        if [ -n "$FLAKY_RETRY_PASSED" ]; then
            printf '%s' "$FLAKY_RETRY_PASSED" | LC_ALL=C sort >> "$RETRY_ARTIFACT_FILE"
        else
            : >> "$RETRY_ARTIFACT_FILE"
        fi
    fi

    if [ $FAILED_TEST_COUNT -ne 0 ]; then
        echo "Failed tests:"
        for test in $FAILED_TESTS; do
            echo $test
        done
    fi

    if [ $WATCHDOG_ERROR_COUNT -ne 0 ]; then
        echo "Harness errors: the watchdog of $WATCHDOG_ERROR_COUNT tests failed (WATCHDOG ERROR in their output):"
        for test in $WATCHDOG_ERROR_TESTS; do
            echo $test
        done
    fi

    echo "*************************************"
fi

# the exit status is the number of failed tests, and of passed tests whose watchdog failed; it has 8 bits, so 256
# failed tests would exit with 0 as if every test had passed
if [ $RUN_FAILURE_COUNT -gt 255 ]; then
    exit 255
fi
exit $RUN_FAILURE_COUNT
