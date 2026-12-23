#!/usr/bin/env python3
"""Run the early-checks commands queued by ci-suites.sh and write its summary inputs."""
# Copyright (C) 2026 Qore Technologies, s.r.o.

from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time


def suite_deadline():
    # The 20 minute job includes artifact download and setup. Leave two minutes for
    # run_tests.sh signal handling, printing logs, core collection and process cleanup.
    budget = min(1200, int(os.environ.get("CI_JOB_TIMEOUT", "1200"))) - 120
    started = os.environ.get("CI_JOB_STARTED_AT")
    if started:
        budget -= max(0, time.time() - datetime.fromisoformat(started.replace("Z", "+00:00")).timestamp())
    return time.monotonic() + min(budget, int(os.environ.get("QORE_EARLY_CHECKS_TIMEOUT", "1080")))


def stop_suite(proc):
    # Let run_tests.sh stop the tests in their own process groups first. Even if
    # the leader exits, a child in the suite group can still hold the log open.
    try:
        os.killpg(proc.pid, signal.SIGTERM)
        try:
            # The runner itself allows 10s before killing a stuck test, then flushes its logs.
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            pass
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def run_suite(directory, number, deadline):
    args = (directory / f"{number}.args").read_bytes().split(b"\0")
    name, *command = map(os.fsdecode, args[:-1])
    # run_tests.sh times each test and dumps its stacks. The other checks need a limit of their own.
    timeout = None if "./run_tests.sh" in command else int(os.environ.get("TEST_TIMEOUT", "300"))
    log = directory / f"{number}.log"
    with log.open("wb") as out:
        if time.monotonic() >= deadline:
            return name, 124, "deadline reached before start"
        try:
            with subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT, start_new_session=True) as proc:
                try:
                    remaining = max(0, deadline - time.monotonic())
                    shared_limit = timeout is None or remaining <= timeout
                    status = proc.wait(timeout=remaining if shared_limit else timeout)
                except subprocess.TimeoutExpired:
                    stop_suite(proc)
                    if shared_limit:
                        return name, 124, "deadline reached while running"
                    return name, 124, f"TIMEOUT after {timeout}s"
        except OSError as error:
            return name, 125, str(error)
    if status < 0:
        return name, 128 - status, f"signal {-status} ({signal.strsignal(-status)})"
    return name, status, f"exit code {status}"


def main(directory, count, workers):
    # Only this thread writes to the job log. Summary row N must still correspond to N.log
    # even if a later suite finished first.
    deadline = suite_deadline()
    rows = {}
    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {pool.submit(run_suite, directory, n, deadline): n for n in range(1, count + 1)}
        for future in as_completed(futures):
            n = futures[future]
            name, status, reason = future.result()
            print(f"=== suite {n}: {name} ===", flush=True)
            with (directory / f"{n}.log").open("rb") as log:
                shutil.copyfileobj(log, sys.stdout.buffer)
            result = "FAILED" if status else "passed"
            print(f"\n=== suite {n}: {name} {result} ({reason}) ===", flush=True)
            rows[n] = f"{status}\t{name}\n"
    (directory / "results").write_text("".join(rows[n] for n in sorted(rows)))


if __name__ == "__main__":
    main(Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]))
