#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# print-stacks.sh <pid>: prints the native call stacks of a process that a test started and that did not end in time
#
# In a CI job, the job's root helper captures them, as the tests' user may not attach a debugger there (see
# examples/test/docker_test/ci-stack-capture.sh, which describes the request and the answer); elsewhere gdb or eu-stack
# runs as the caller.  The first line tells the result:
# - "stacks of process <pid> (<tool>):": the tool's output follows
# - "no stacks: <reasons>": they cannot be had here: no tool is installed, or it may not attach to the process
# - "stacks failed: <reasons>": anything else, such as a time limit, no answer from the helper or a process that ended
# Always returns 0: the test reports the process itself.

pid=$1
secs=30

case "$pid" in
    ''|0*|*[!0-9]*) echo "stacks failed: '$pid' is not a process ID"; exit 0 ;;
esac
if ! command -v timeout > /dev/null 2>&1; then
    echo "no stacks: there is no timeout command"
    exit 0
fi

dir=$(mktemp -d "${TMPDIR:-/tmp}/print-stacks.XXXXXX") || { echo "stacks failed: no temporary directory"; exit 0; }
trap 'rm -f "$dir/reply" "$dir/out"; rmdir "$dir"' EXIT

# asks the CI job's helper to run the given tool; the answer is in $dir/out; sets $why if there is no whole answer
ask_helper() {
    rm -f "$dir/reply"
    if ! mkfifo -m 600 "$dir/reply"; then
        why="the FIFO for the helper's answer cannot be made"
        return
    fi
    # the open of the helper's FIFO blocks if the helper has ended
    if [ ! -p "$QORE_TEST_STACK_CAPTURE_HELPER" ] || ! timeout -s KILL 5 sh -c 'printf "%s\n" "$2" > "$1"' sh \
            "$QORE_TEST_STACK_CAPTURE_HELPER" "$pid $secs $QORE_TEST_PROCESS_MARK $1 $dir/reply" 2>/dev/null; then
        why="the helper did not take the request"
        return
    fi
    # the status line ends the answer
    timeout -s KILL $((secs + 30)) awk '{ print } /^qore-stack-capture-status: / { exit }' "$dir/reply" \
        > "$dir/out" 2>/dev/null
    status=$(sed -n 's/^qore-stack-capture-status: //p' "$dir/out")
    if [ -z "$status" ]; then
        why="no whole answer from the helper (limit $((secs + 30))s)"
    fi
}

# runs the given tool as the caller; the output is in $dir/out; sets $why if it is not installed
run_tool() {
    if ! command -v "$1" > /dev/null 2>&1; then
        why="$1 is not installed"
        return
    fi
    case "$1" in
        # without the values of the functions' arguments, which can be texts of the program
        gdb)
            DEBUGINFOD_URLS= timeout -s KILL $secs gdb -nx -batch -iex "set auto-load off" \
                -iex "set debuginfod enabled off" -iex "set print frame-arguments none" \
                -p "$pid" -ex "thread apply all bt" < /dev/null > "$dir/out" 2>&1
            ;;
        *) DEBUGINFOD_URLS= timeout -s KILL $secs "$1" -p "$pid" < /dev/null > "$dir/out" 2>&1 ;;
    esac
    status=$?
}

result="no stacks"
reasons=""
for tool in gdb eu-stack; do
    : > "$dir/out"
    why=""
    status=""
    # the shell reports a command that a time limit killed on its own stderr: it is not part of the stacks
    {
        if [ -n "$QORE_TEST_STACK_CAPTURE_HELPER" ] && [ -n "$QORE_TEST_PROCESS_MARK" ]; then
            ask_helper $tool
        else
            run_tool $tool
        fi
    } 2>/dev/null
    if grep -q '^#[0-9]' "$dir/out"; then
        echo "stacks of process $pid ($tool):"
        grep -v '^qore-stack-capture-status: ' "$dir/out"
        exit 0
    fi
    if [ -z "$why" ]; then
        # a tool that was killed at its limit has status 137
        why="status $status, limit ${secs}s: $(grep -v '^qore-stack-capture-status: ' "$dir/out" | tail -n 3 \
            | tr '\n' ' ')"
    fi
    # only these two reasons are the environment's: the tool is not installed, or it may not attach
    if [ "$why" != "$tool is not installed" ] \
            && ! grep -qE "^qore-stack-capture: refused: ($tool is not installed|ptrace restricted: )" "$dir/out" \
            && ! grep -qE '^(ptrace: Operation not permitted|eu-stack: .*(Operation not permitted|Permission denied))' \
                "$dir/out"; then
        result="stacks failed"
    fi
    reasons="${reasons:+$reasons; }$tool: $why"
done
echo "$result: $reasons"
