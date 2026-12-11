#!/bin/sh
# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Sourced by the CI scripts that build Qore (build.sh, test-macos.sh, build-separate-units.sh, build-perf.sh): keeps the
# compiler output of a build in a log for the check-build-warnings job (check-build-warnings.py, qore#7757).

#! qore_ci_build_logged LOG COMMAND...: runs the command, shows its output as it is written and keeps it in LOG
#  The first line of the log names the source directory of the build (QORE_SRC_DIR), so that the checker finds the
#  files of the tree in it however the runner names its build directory.  The status is the command's: sh has no
#  pipefail, so it goes around the pipe in a file, and the status of the pipe (tee's) never ends a script that runs
#  with set -e; a build that wrote no status (its group was killed) did not end normally and fails with 255, and a
#  build that passed fails with tee's status when tee failed, as the log is then incomplete (GNU tee that cannot write
#  the file, ENOSPC or EIO, still copies the output and exits 1), and the warning check would read a log without its
#  output.  The status file is not removed if the calling shell is killed (a trap would replace the caller's).
qore_ci_build_logged() {
    qore_ci_build_log=$1
    shift
    printf 'qore-ci-build-log source-dir=%s\n' "${QORE_SRC_DIR}" > "${qore_ci_build_log}"
    # after the header, in TMPDIR (also on macOS, whose mktemp without a template ignores it).  A log that cannot be
    # written ends a caller that calls the helper as a command of its own under set -e (test-macos.sh, build-perf.sh,
    # build-separate-units.sh) at the header, before a status file exists; a caller that tests the helper's status
    # (build.sh: "qore_ci_build_logged ... || build_rc=$?", in which set -e does not apply) runs the build, whose tee
    # cannot write the log either, and gets "the build log is incomplete" with tee's status when the build passed, or
    # "the build failed" with the build's own status when it failed; no status file is left in either case
    qore_ci_build_status=$(mktemp "${TMPDIR:-/tmp}/qore-ci-build-status.XXXXXX")
    qore_ci_build_tee_rc=0
    # the group is a subshell of the pipe: set -e of the calling script would end it at a failed command, before its
    # status is written, so it is turned off there
    {
        set +e
        # GNU make groups the compiler output of each parallel target, including recursive makes started by CMake.
        # Ninja already groups each command. Keep MAKEFLAGS local to the logged build.
        export MAKEFLAGS="${MAKEFLAGS:+${MAKEFLAGS} }--output-sync=target"
        "$@" 2>&1
        echo $? > "${qore_ci_build_status}"
    } | tee -a "${qore_ci_build_log}" || qore_ci_build_tee_rc=$?
    # a missing or empty status file must not end a script that runs with set -e, whose assignment would take cat's
    # status
    qore_ci_build_rc=$(cat "${qore_ci_build_status}" 2>/dev/null) || qore_ci_build_rc=
    rm -f "${qore_ci_build_status}"
    if [ -z "${qore_ci_build_rc}" ]; then
        echo "the build did not end normally (it wrote no exit status): $*"
        qore_ci_build_rc=255
    elif [ "${qore_ci_build_rc}" != 0 ]; then
        echo "the build failed (exit code ${qore_ci_build_rc}): $*"
    elif [ "${qore_ci_build_tee_rc}" != 0 ]; then
        echo "the build log is incomplete (tee exit ${qore_ci_build_tee_rc}): $*"
        qore_ci_build_rc=${qore_ci_build_tee_rc}
    fi
    return "${qore_ci_build_rc}"
}
