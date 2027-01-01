#!/usr/bin/env python3
"""Tests for ci-job-processes.sh and ci-stack-capture.sh (Commit 2: zero /proc/*/environ reads, comm-only output).

Verifies:
- static guard: neither ci-job-processes.sh nor ci-stack-capture.sh reads /proc/*/environ, runs ps -E, or uses
  ps -o command=;
- inside a verifiable private PID namespace (unshare -U --map-current-user -p -f --mount-proc): a child that calls
  setsid() and whose parent exits (adopted by PID 1 in the namespace) IS found by qore_ci_end_job_processes(), listed
  by PID and comm (never full cmdline), killed, and returns exit code 1;
- outside a private PID namespace: qore_ci_end_job_processes() logs the fixed "CI-LEFTOVER:" notice line, inspects
  only the job's own tree and session, and never touches or prints foreign processes;
- qore_ci_running_processes(): identifies BusyBox timeout watchers as "watcher <pid>", prints comm-only for other
  processes, prints "qore (<script basename>)" only for comm == qore (no path, no other arguments), and skips
  zombies and PF_EXITING processes.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[3]
CI_JOB_PROCESSES = ROOT / "examples/test/docker_test/ci-job-processes.sh"
CI_STACK_CAPTURE = ROOT / "examples/test/docker_test/ci-stack-capture.sh"
IS_LINUX = os.path.isdir("/proc/self/task")

# A shell function for the scripts below: prints ORPHAN_ALIVE=0 if the process has ended or ends within 10 seconds.
# SIGKILL ends a process after kill has returned, and "kill -0" also succeeds for a zombie that PID 1 has not reaped
# yet; a pidfd is readable as soon as the process has ended
ORPHAN_STATE = r'''
orphan_state() {
    python3 -I -S -c '
import os, select, sys
try:
    fd = os.pidfd_open(int(sys.argv[1]))
except ProcessLookupError:
    print("ORPHAN_ALIVE=0")
else:
    print("ORPHAN_ALIVE=%d" % (not select.select([fd], [], [], 10)[0]))
' "$1"
}
'''


def has_user_pid_ns():
    unshare = shutil.which("unshare")
    if not unshare or not IS_LINUX:
        return False
    return subprocess.run([unshare, "-U", "--map-current-user", "-p", "-f", "--mount-proc", "true"],
                          capture_output=True).returncode == 0


class CiProcessScriptsStaticTest(unittest.TestCase):
    def test_no_environ_scan_or_ps_e_in_ci_helpers(self):
        for path in (CI_JOB_PROCESSES, CI_STACK_CAPTURE):
            with self.subTest(file=path.name):
                code = "\n".join(line for line in path.read_text().splitlines()
                                 if not line.lstrip().startswith("#"))
                self.assertNotRegex(code, r"/proc/[^\s'\"]*/environ")
                self.assertNotRegex(code, r"\bps\s+-E\b")
                self.assertNotRegex(code, r"\bps\b[^\n]*-o\s+command=")

    def test_shell_syntax_clean(self):
        for path in (CI_JOB_PROCESSES, CI_STACK_CAPTURE):
            with self.subTest(file=path.name):
                res = subprocess.run(["sh", "-n", str(path)], capture_output=True, text=True)
                self.assertEqual(0, res.returncode, res.stderr)


@unittest.skipUnless(IS_LINUX, "Linux /proc tests")
class CiJobProcessesBehaviorTest(unittest.TestCase):
    def test_running_processes_comm_qore_basename_watcher_and_exiting(self):
        with tempfile.TemporaryDirectory(prefix="qore-ci-proc-") as d:
            proc = Path(d)
            # 101: BusyBox timeout watcher (exe -> /bin/busybox, comm -> timeout)
            p101 = proc / "101"
            p101.mkdir()
            (p101 / "exe").symlink_to("/bin/busybox")
            (p101 / "stat").write_text("101 (timeout) S 1 101 101 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 100\n")
            (p101 / "cmdline").write_bytes(b"timeout\0-s\0KILL\060\0sleep\060\0")
            # 102: qore process with secret flag + script path -> must print only "qore (my_test.qtest)"
            p102 = proc / "102"
            p102.mkdir()
            (p102 / "exe").symlink_to("/usr/bin/qore")
            (p102 / "stat").write_text("102 (qore) S 1 102 102 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 100\n")
            (p102 / "cmdline").write_bytes(b"/usr/bin/qore\0--secret=TOPSECRET99\0/private/dir/my_test.qtest\0--extra\0")
            # 103: ordinary process with secret arguments -> comm only
            p103 = proc / "103"
            p103.mkdir()
            (p103 / "exe").symlink_to("/bin/sleep")
            (p103 / "stat").write_text("103 (sleep) S 1 103 103 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 100\n")
            (p103 / "cmdline").write_bytes(b"/bin/sleep\0SECRET_ARG_123\0")
            # 104: zombie -> skipped
            p104 = proc / "104"
            p104.mkdir()
            (p104 / "stat").write_text("104 (sleep) Z 1 104 104 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 100\n")
            # 105: PF_EXITING (flags=4) -> skipped
            p105 = proc / "105"
            p105.mkdir()
            (p105 / "stat").write_text("105 (sleep) S 1 105 105 0 -1 4 0 0 0 0 0 0 0 20 0 1 0 100\n")

            res = subprocess.run(
                ["sh", "-c", '. "$1"; qore_ci_running_processes 101 102 103 104 105', "sh", str(CI_JOB_PROCESSES)],
                env=dict(os.environ, QORE_CI_PROC=str(proc)), capture_output=True, text=True, timeout=15
            )
            self.assertEqual(0, res.returncode, res.stderr)
            self.assertEqual([
                "watcher 101",
                "running 102 qore (my_test.qtest)",
                "running 103 sleep",
            ], res.stdout.splitlines(), res.stdout)
            self.assertNotIn("TOPSECRET99", res.stdout)
            self.assertNotIn("SECRET_ARG_123", res.stdout)
            self.assertNotIn("/private/dir", res.stdout)

    @unittest.skipUnless(has_user_pid_ns(),
                         "unshare -U --map-current-user -p -f --mount-proc not permitted here (likely unprivileged CI container)")
    def test_private_pid_namespace_finds_and_kills_setsid_double_fork_orphan(self):
        # Spinster MUST: a child that calls setsid() and whose parent ends MUST be found and killed in a private PID
        # namespace, listed by PID and comm only (no cmdline args), with no CI-LEFTOVER outside-namespace notice.
        script = ORPHAN_STATE + r'''
set -e
. "$1"
python3 -I -S -c '
import os, subprocess
if os.fork() == 0:
    os.setsid()
    p = subprocess.Popen(["/bin/sleep", "600"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    open("orphan.pid", "w").write(str(p.pid))
    os._exit(0)
'
# wait until orphan.pid exists and its intermediate parent has exited (orphan adopted by PID 1)
i=0
while [ $i -lt 50 ] && [ ! -s orphan.pid ]; do sleep 0.02; i=$((i + 1)); done
sleep 0.05
rc=0
qore_ci_end_job_processes || rc=$?
echo "END_RC=$rc"
opid=$(cat orphan.pid)
echo "ORPHAN_PID=$opid"
orphan_state "$opid"
'''
        with tempfile.TemporaryDirectory(prefix="qore-ci-ns-") as d:
            res = subprocess.run(
                ["unshare", "-U", "--map-current-user", "-p", "-f", "--mount-proc",
                 "sh", "-c", script, "sh", str(CI_JOB_PROCESSES)],
                cwd=d, capture_output=True, text=True, timeout=30
            )
            out = res.stdout + res.stderr
            self.assertIn("END_RC=1", out)
            self.assertIn("ORPHAN_ALIVE=0", out)
            self.assertIn("*** ERROR: processes the job started are still running; they are killed: ***", out)
            self.assertRegex(out, r"  pid \d+: sleep\b")
            self.assertNotIn("sleep 600", out)
            self.assertNotIn("CI-LEFTOVER:", out)

    def test_outside_private_pid_namespace_prints_notice_and_leaves_foreign_untouched(self):
        # Spinster MUST + Cuttah notice: outside a private PID namespace (synthetic host /proc where PID 1 is systemd),
        # prints fixed "CI-LEFTOVER: ..." notice and inspects only job tree & session, never touching foreign PIDs.
        with tempfile.TemporaryDirectory(prefix="qore-ci-host-") as d:
            proc = Path(d)
            # PID 1 = host systemd (not private PID namespace)
            (proc / "1").mkdir()
            (proc / "1" / "stat").write_text("1 (systemd) S 0 1 1 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 1\n")
            # PID 50 = job shell (ppid 1, sid 50)
            (proc / "50").mkdir()
            (proc / "50" / "stat").write_text("50 (sh) S 1 50 50 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 10\n")
            # PID 99 = foreign unrelated process (ppid 1, sid 99) -> MUST NOT be listed!
            (proc / "99").mkdir()
            (proc / "99" / "stat").write_text("99 (foreign) S 1 99 99 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 20\n")

            res = subprocess.run(
                ["sh", "-c", '. "$1"; qore_ci_end_job_processes', "sh", str(CI_JOB_PROCESSES)],
                env=dict(os.environ, QORE_CI_PROC=str(proc), QORE_CI_SELF_PID="50",
                         QORE_CI_ESCAPED_TESTS="Daemon.qtest"),
                capture_output=True, text=True, timeout=15
            )
            out = res.stdout + res.stderr
            self.assertEqual(0, res.returncode, out)
            self.assertIn("CI-LEFTOVER:", out)
            self.assertIn("Daemon.qtest", out)
            self.assertNotIn("foreign", out)
            self.assertNotIn("pid 99", out)
            self.assertIn("-- no process the job started is still running --", out)

    def test_pid_ns_is_private_compares_links(self):
        # MUST 3: pure link comparison against initial PID namespace inode (4026531836).
        cases = [
            ("pid:[4026531836]", "", 1),
            ("pid:[4026532999]", "", 0),
            ("", "", 1),
            ("mnt:[4026532999]", "", 1),
            ("pid:[]", "", 1),
            ("pid:[notanumber]", "", 1),
            ("garbage", "", 1),
            ("pid:[999]", "999", 1),
            ("pid:[1000]", "999", 0),
        ]
        for link, init_ino, expect_rc in cases:
            with self.subTest(link=link, init_ino=init_ino):
                cmd = '. "$1"; qore_ci_pid_ns_is_private "$2"' + (' "$3"' if init_ino else '')
                args = ["sh", "-c", cmd, "sh", str(CI_JOB_PROCESSES), link]
                if init_ino:
                    args.append(init_ino)
                res = subprocess.run(args, capture_output=True, text=True, timeout=10)
                self.assertEqual(expect_rc, res.returncode, f"link={link!r} init_ino={init_ino!r}")

    def test_custom_host_pid1_with_init_ns_inode_leaves_foreign_untouched(self):
        # MUST 3: even if host PID 1 has a name not in the blacklist and shares our UID, init ns inode
        # pid:[4026531836] proves we are NOT in a private PID namespace, so foreign PID 99 is never touched.
        with tempfile.TemporaryDirectory(prefix="qore-ci-initns-") as d:
            proc = Path(d)
            (proc / "1").mkdir()
            (proc / "1" / "stat").write_text("1 (custom-host-init) S 0 1 1 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 1\n")
            (proc / "50" / "ns").mkdir(parents=True)
            (proc / "50" / "stat").write_text("50 (sh) S 1 50 50 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 10\n")
            (proc / "50" / "ns" / "pid").symlink_to("pid:[4026531836]")
            (proc / "99").mkdir()
            (proc / "99" / "stat").write_text("99 (foreign) S 1 99 99 0 -1 0 0 0 0 0 0 0 0 20 0 1 0 20\n")

            res = subprocess.run(
                ["sh", "-c", '. "$1"; qore_ci_end_job_processes', "sh", str(CI_JOB_PROCESSES)],
                env=dict(os.environ, QORE_CI_PROC=str(proc), QORE_CI_SELF_PID="50"),
                capture_output=True, text=True, timeout=15
            )
            out = res.stdout + res.stderr
            self.assertEqual(0, res.returncode, out)
            self.assertIn("CI-LEFTOVER:", out)
            self.assertNotIn("foreign", out)
            self.assertNotIn("pid 99", out)

    @unittest.skipUnless(has_user_pid_ns(),
                         "unshare -U --map-current-user -p -f --mount-proc not permitted here (likely unprivileged CI container)")
    def test_private_pid_namespace_spares_preexisting_processes(self):
        # MUST 3: processes that already existed before qore_ci_mark_job_processes() are spared even inside a
        # private PID namespace, while post-mark leaked orphans are still found and killed.
        script = ORPHAN_STATE + r'''
set -e
. "$1"
# Pre-existing process started BEFORE qore_ci_mark_job_processes:
/bin/sleep 600 </dev/null >/dev/null 2>&1 &
pre_pid=$!
qore_ci_mark_job_processes
# Post-mark leaked setsid() orphan:
python3 -I -S -c '
import os, subprocess
if os.fork() == 0:
    os.setsid()
    p = subprocess.Popen(["/bin/sleep", "600"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    open("orphan.pid", "w").write(str(p.pid))
    os._exit(0)
'
i=0
while [ $i -lt 50 ] && [ ! -s orphan.pid ]; do sleep 0.02; i=$((i + 1)); done
sleep 0.05
rc=0
qore_ci_end_job_processes || rc=$?
echo "END_RC=$rc"
opid=$(cat orphan.pid)
if kill -0 "$pre_pid" 2>/dev/null; then
    echo "PRE_ALIVE=1"
else
    echo "PRE_ALIVE=0"
fi
orphan_state "$opid"
kill -KILL "$pre_pid" 2>/dev/null || true
wait "$pre_pid" 2>/dev/null || true
'''
        with tempfile.TemporaryDirectory(prefix="qore-ci-pre-") as d:
            res = subprocess.run(
                ["unshare", "-U", "--map-current-user", "-p", "-f", "--mount-proc",
                 "sh", "-c", script, "sh", str(CI_JOB_PROCESSES)],
                cwd=d, capture_output=True, text=True, timeout=30
            )
            out = res.stdout + res.stderr
            self.assertIn("END_RC=1", out)
            self.assertIn("PRE_ALIVE=1", out)
            self.assertIn("ORPHAN_ALIVE=0", out)
            self.assertNotIn("CI-LEFTOVER:", out)

    @unittest.skipUnless(has_user_pid_ns(),
                         "unshare -U --map-current-user -p -f --mount-proc not permitted here (likely unprivileged CI container)")
    def test_private_pid_namespace_tree_only_and_nested_mark_spare_post_mark_sibling(self):
        # Inside a private PID namespace, both QORE_CI_JOB_TREE_ONLY=1 and an ancestor QORE_CI_JOB_MARK restrict
        # qore_ci_end_job_processes() to the nested job's own tree and session, sparing post-mark sibling processes
        # while still killing the nested job's own leftover children.
        script = r'''
set -e
ci_helper="$1"
mode="$2"
. "$ci_helper"
if [ "$mode" = nested ]; then
    qore_ci_mark_job_processes
fi
python3 -I -c '
import os, subprocess, sys, time
from pathlib import Path

ci_helper, mode = sys.argv[1], sys.argv[2]
d = Path(".")
for p in ("marked", "sibling-ready", "child.pid"):
    if (d / p).exists():
        (d / p).unlink()

env = dict(os.environ)
if mode == "tree_only":
    env.pop("QORE_CI_JOB_MARK", None)
    env["QORE_CI_JOB_TREE_ONLY"] = "1"
else:
    env.pop("QORE_CI_JOB_TREE_ONLY", None)

inner = r"""
set -e
. "$1"
qore_ci_mark_job_processes
/bin/sleep 600 </dev/null >/dev/null 2>&1 &
echo $! > child.pid
touch marked
i=0
while [ $i -lt 300 ]; do
    [ -f sibling-ready ] && break
    sleep 0.02
    i=$((i + 1))
done
rc=0
qore_ci_end_job_processes || rc=$?
echo "INNER_RC=$rc"
"""
proc = subprocess.Popen(
    ["sh", "-c", inner, "sh", ci_helper],
    env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    start_new_session=True,
)
sibling = None
try:
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline and not (d / "marked").exists():
        time.sleep(0.02)
    assert (d / "marked").exists(), "inner did not mark"
    # Spawn foreign sibling AFTER inner called qore_ci_mark_job_processes()
    sibling = subprocess.Popen(
        ["/bin/sleep", "600"],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        start_new_session=True,
    )
    (d / "sibling-ready").touch()
    out, err = proc.communicate(timeout=30)
    combined = out + err
    assert "INNER_RC=1" in combined, combined
    assert "CI-LEFTOVER:" not in combined, combined
    child_pid = int((d / "child.pid").read_text().strip())
    assert f"pid {child_pid}: sleep" in combined, combined
    assert sibling.poll() is None, f"sibling killed in mode={mode}: {combined}"
    os.kill(sibling.pid, 0)
    # Wait briefly for killed child to be gone (or zombie awaiting namespace PID 1 reap)
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        try:
            os.kill(child_pid, 0)
        except ProcessLookupError:
            break
        try:
            stat_txt = Path(f"/proc/{child_pid}/stat").read_text()
            if stat_txt.rsplit(") ", 1)[1].split(" ", 1)[0] in ("Z", "X", "x"):
                break
        except OSError:
            break
        time.sleep(0.02)
    else:
        raise AssertionError(f"child {child_pid} survived")
    print(f"MODE_OK={mode}")
finally:
    if proc.poll() is None:
        proc.kill()
        proc.wait(timeout=5)
    if sibling is not None:
        if sibling.poll() is None:
            sibling.kill()
        sibling.wait(timeout=5)
' "$ci_helper" "$mode"
'''
        for mode in ("tree_only", "nested"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory(prefix=f"qore-ci-{mode}-") as d:
                res = subprocess.run(
                    ["unshare", "-U", "--map-current-user", "-p", "-f", "--mount-proc",
                     "sh", "-c", script, "sh", str(CI_JOB_PROCESSES), mode],
                    cwd=d, capture_output=True, text=True, timeout=30
                )
                out = res.stdout + res.stderr
                self.assertEqual(0, res.returncode, out)
                self.assertIn(f"MODE_OK={mode}", out)


if __name__ == "__main__":
    unittest.main()
