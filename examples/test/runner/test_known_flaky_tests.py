#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Offline unit tests and behavioral fixtures for the known-flaky test single-retry mechanism (qore#9321).

- Uses RunnerTree and break_fifo() from examples/test/runner/test_watchdog.py (zero real Qore build needed,
  zero sleeps, process-group-safe, isolated per-test TMPDIR).
- Pure schema / scope-matching unit tests run completely offline without touching GitHub or CI.
- Behavioral tests execute real run_tests.sh subprocesses in both serial (QORE_TEST_JOBS=1) and parallel
  (QORE_TEST_JOBS=2) modes covering:
    * listed test passes on retry (serial + parallel) with visible retry banner and summary
    * listed test fails twice -> fails job, never retries a 3rd time
    * unlisted test fails -> never retried (1 attempt)
    * scope mismatch (wrong job / platform) -> never retried (1 attempt)
    * shard-stripped CI_JOB_NAME matching (e.g. "test-jit-ubuntu-amd64 2/2" matches "test-jit-ubuntu-amd64")
    * local default (QORE_TEST_RETRY_FLAKY unset / 0) -> never retried
    * fresh TMPDIR per retry attempt under QORE_TEST_TMP_LEAKS=fail
    * watchdog errors (break_fifo): never retried and never masked in serial or parallel runs

"""

import os
from pathlib import Path
import re
import sys
import tempfile
import textwrap
import unittest


ROOT = (
    Path(os.environ["QORE_TEST_TREE_ROOT"]).resolve()
    if "QORE_TEST_TREE_ROOT" in os.environ
    else Path(__file__).resolve().parents[3]
)
RUNNER_DIR = ROOT / "examples" / "test" / "runner"
if str(RUNNER_DIR) not in sys.path:
    sys.path.insert(0, str(RUNNER_DIR))

from test_watchdog import RunnerTree  # noqa: E402

# Single source of truth for interface tokens between run_tests.sh, .gitlab-ci.yml, and this suite.
CONTRACT = {
    "list_relpath": "examples/test/runner/known-flaky-tests.tsv",
    "enable_env": "QORE_TEST_RETRY_FLAKY",
    "file_env": "QORE_TEST_FLAKY_FILE",
    "job_env": "CI_JOB_NAME",
    "retry_banner_re": re.compile(r"FLAKY RETRY.*#\d+", re.I),
    "summary_heading": "Flaky tests (passed on retry):",
    "valid_platforms": frozenset({"macos", "alpine", "ubuntu", "linux", "arm64", "amd64"}),
}

ISSUE_RE = re.compile(r"^#[1-9][0-9]*$")
SHARD_SUFFIX_RE = re.compile(r" \d+/\d+$")
CI_JOB_RE = re.compile(r"^(test-[a-z0-9-]+|nightly-[a-z0-9-]+):$", re.M)


def canonical_ci_jobs(root=ROOT):
    """Extracts canonical CI test job names from .gitlab-ci.yml (without shard suffixes)."""
    ci_yml = Path(root) / ".gitlab-ci.yml"
    if not ci_yml.is_file():
        return frozenset()
    return frozenset(CI_JOB_RE.findall(ci_yml.read_text(encoding="utf-8")))


def normalize_job_name(ci_job_name):
    """Strips a trailing GitLab parallel shard suffix (' 2/2'), matching run_tests.sh:378."""
    return SHARD_SUFFIX_RE.sub("", (ci_job_name or "").strip())


def parse_flaky_list(text, root=None, valid_jobs=None):
    """Parses and validates a known-flaky-tests.tsv payload.

    Returns a list of (test_path, scope, issue) tuples or raises ValueError with a diagnostic reason.
    Format: 3 tab-separated columns: test_path<TAB>scope<TAB>issue (#N).
    """
    if valid_jobs is None and root is not None:
        valid_jobs = canonical_ci_jobs(root)
    valid_scopes = set(CONTRACT["valid_platforms"]) | set(valid_jobs or ())

    entries = []
    seen_keys = set()
    for lineno, raw in enumerate(text.splitlines(), 1):
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        fields = raw.split("\t")
        if len(fields) != 3:
            raise ValueError(
                f"line {lineno}: expected 3 tab-separated columns (test_path, scope, issue), got {len(fields)}: {raw!r}"
            )
        test_path, scope, issue = (f.strip() for f in fields)
        if not test_path:
            raise ValueError(f"line {lineno}: empty test_path")
        if test_path.startswith("./") or test_path.startswith("/"):
            raise ValueError(f"line {lineno}: test_path must be relative to repo root without leading './' or '/': {test_path!r}")
        if not test_path.endswith(".qtest"):
            raise ValueError(f"line {lineno}: test_path must end with '.qtest': {test_path!r}")
        if root is not None and not (Path(root) / test_path).is_file():
            raise ValueError(f"line {lineno}: test file does not exist: {test_path!r}")

        if not scope:
            raise ValueError(f"line {lineno}: empty scope")
        if scope in ("*", "all", "any") or "*" in scope or "," in scope:
            raise ValueError(f"line {lineno}: wildcard or multi-value scope is forbidden: {scope!r}")
        if SHARD_SUFFIX_RE.search(scope):
            raise ValueError(f"line {lineno}: scope must not include a shard suffix: {scope!r}")
        if valid_scopes and scope not in valid_scopes:
            raise ValueError(f"line {lineno}: unknown CI job or platform scope: {scope!r}")

        if not issue:
            raise ValueError(f"line {lineno}: missing issue number")
        if not ISSUE_RE.match(issue):
            raise ValueError(f"line {lineno}: issue must match '#<positive-int>', got {issue!r}")

        key = (test_path, scope)
        if key in seen_keys:
            raise ValueError(f"line {lineno}: duplicate (test_path, scope) entry: {key!r}")
        seen_keys.add(key)
        entries.append((test_path, scope, issue))

    if entries != sorted(entries, key=lambda e: (e[0], e[1])):
        raise ValueError("entries must be sorted by (test_path, scope)")
    return entries


def scope_matches(scope, ci_job_name="", platforms=()):
    """Returns True iff a validated scope token matches the active CI job or platform tags."""
    job = normalize_job_name(ci_job_name)
    if job and scope == job:
        return True
    return scope in set(platforms)


def write_flaky_file(tree, lines):
    """Writes a synthetic known-flaky-tests.tsv into the isolated RunnerTree."""
    path = tree.root / CONTRACT["list_relpath"]
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def add_counting_test(tree, rel_name, fail_until=0, leak_on_attempts=(), extra_header="", directory="tests"):
    """Adds a deterministic Python stand-in .qtest that counts invocations via a state file in tree.root.

    - fail_until=0: always passes
    - fail_until=1: fails attempt 1, passes attempt 2+
    - fail_until=99: always fails
    - leak_on_attempts=(1,): writes a leftover file into TMPDIR on attempt 1
    Returns (test_relpath, counter_file_path, tmpdir_log_path).
    """
    safe = rel_name.replace("/", "_")
    counter_file = tree.root / f".attempts-{safe}"
    tmpdir_log = tree.root / f".tmpdirs-{safe}"
    script = extra_header + textwrap.dedent(f"""\
        import os, pathlib, sys
        counter = pathlib.Path({str(counter_file)!r})
        attempt = int(counter.read_text().strip()) + 1 if counter.exists() else 1
        counter.write_text(str(attempt))
        tlog = pathlib.Path({str(tmpdir_log)!r})
        with tlog.open("a") as fh:
            fh.write(os.environ.get("TMPDIR", "") + "\\n")
        if attempt in {tuple(leak_on_attempts)!r}:
            (pathlib.Path(os.environ["TMPDIR"]) / f"leak-attempt-{{attempt}}.tmp").write_text("x")
        print(f"fixture {rel_name} attempt={{attempt}} mark={{os.environ.get('QORE_TEST_PROCESS_MARK')}}", flush=True)
        sys.exit(1 if attempt <= {int(fail_until)} else 0)
    """)
    path = tree.add_test(rel_name, script, directory=directory)
    return str(path.relative_to(tree.root)), counter_file, tmpdir_log


def read_attempts(counter_file):
    return int(counter_file.read_text().strip()) if counter_file.exists() else 0


class KnownFlakyListSchemaTest(unittest.TestCase):
    """Offline schema, format, and scope-matching tests (no GitHub API, no live CI)."""

    SAMPLE_JOBS = frozenset({
        "test-ubuntu-amd64",
        "test-ubuntu-arm64",
        "test-alpine-amd64",
        "test-alpine-arm64",
        "test-tiered-ubuntu-amd64",
        "test-jit-ubuntu-amd64",
        "test-ir-ubuntu-amd64",
        "test-ast-ubuntu-amd64",
        "test-tsan-ubuntu-amd64",
        "test-macos",
        "test-perf",
    })

    def test_valid_entries_parse_and_preserve_order(self):
        payload = textwrap.dedent("""\
            # comment line

            examples/test/qlib/HttpServerAsyncIo/HttpListenerRemovalRace.qtest\ttest-macos\t#9305
            examples/test/qlib/WebSocketHandler/WebSocketStreamSendStall.qtest\ttest-jit-ubuntu-amd64\t#9284
            examples/test/qore/classes/HTTPClient/HttpClientEarlyResponse.qtest\tarm64\t#9110
        """)
        entries = parse_flaky_list(payload, valid_jobs=self.SAMPLE_JOBS)
        self.assertEqual([
            ("examples/test/qlib/HttpServerAsyncIo/HttpListenerRemovalRace.qtest", "test-macos", "#9305"),
            ("examples/test/qlib/WebSocketHandler/WebSocketStreamSendStall.qtest", "test-jit-ubuntu-amd64", "#9284"),
            ("examples/test/qore/classes/HTTPClient/HttpClientEarlyResponse.qtest", "arm64", "#9110"),
        ], entries)

    def test_missing_issue_number_is_rejected(self):
        for bad in (
            "examples/test/a.qtest\ttest-jit-ubuntu-amd64\n",
            "examples/test/a.qtest\ttest-jit-ubuntu-amd64\t\n",
            "examples/test/a.qtest\ttest-jit-ubuntu-amd64\t   \n",
        ):
            with self.subTest(bad=bad):
                with self.assertRaisesRegex(ValueError, "3 tab-separated|missing issue"):
                    parse_flaky_list(bad, valid_jobs=self.SAMPLE_JOBS)

    def test_malformed_issue_number_is_rejected(self):
        for bad_issue in ("9284", "#0", "#abc", "qore#9284", "#9284 extra", "TBD"):
            with self.subTest(bad_issue=bad_issue):
                payload = f"examples/test/a.qtest\ttest-jit-ubuntu-amd64\t{bad_issue}\n"
                with self.assertRaisesRegex(ValueError, "issue must match"):
                    parse_flaky_list(payload, valid_jobs=self.SAMPLE_JOBS)

    def test_invalid_wildcard_or_sharded_scope_is_rejected(self):
        for bad_scope in ("*", "all", "any", "test-*", "test-macos,test-jit-ubuntu-amd64",
                          "test-jit-ubuntu-amd64 2/2", "test-nonexistent-job", ""):
            with self.subTest(bad_scope=bad_scope):
                payload = f"examples/test/a.qtest\t{bad_scope}\t#9284\n"
                with self.assertRaises(ValueError):
                    parse_flaky_list(payload, valid_jobs=self.SAMPLE_JOBS)

    def test_invalid_paths_duplicates_and_unsorted_are_rejected(self):
        for bad in (
            "./examples/test/a.qtest\ttest-macos\t#9305\n",
            "/examples/test/a.qtest\ttest-macos\t#9305\n",
            "examples/test/a.q\ttest-macos\t#9305\n",
            "examples/test/a.qtest\ttest-macos\t#9305\nexamples/test/a.qtest\ttest-macos\t#9305\n",
            "examples/test/b.qtest\ttest-macos\t#9305\nexamples/test/a.qtest\ttest-macos\t#9284\n",
        ):
            with self.subTest(bad=bad):
                with self.assertRaises(ValueError):
                    parse_flaky_list(bad, valid_jobs=self.SAMPLE_JOBS)

    def test_nonexistent_file_on_disk_is_rejected(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-schema-") as d:
            with self.assertRaisesRegex(ValueError, "does not exist"):
                parse_flaky_list(
                    "examples/test/does/not/exist.qtest\ttest-macos\t#9305\n",
                    root=Path(d),
                    valid_jobs=self.SAMPLE_JOBS,
                )

    def test_scope_matching_rules(self):
        # Exact CI job and shard-stripped CI job
        self.assertTrue(scope_matches("test-jit-ubuntu-amd64", ci_job_name="test-jit-ubuntu-amd64"))
        self.assertTrue(scope_matches("test-jit-ubuntu-amd64", ci_job_name="test-jit-ubuntu-amd64 2/2"))
        self.assertFalse(scope_matches("test-jit-ubuntu-amd64", ci_job_name="test-ir-ubuntu-amd64 2/2"))
        self.assertFalse(scope_matches("test-jit-ubuntu-amd64", ci_job_name="test-ubuntu-amd64 1/2"))
        # Platform token matching
        self.assertTrue(scope_matches("macos", ci_job_name="test-macos", platforms=("macos", "arm64")))
        self.assertFalse(scope_matches("macos", ci_job_name="test-ubuntu-arm64 1/2", platforms=("linux", "ubuntu", "arm64")))
        self.assertTrue(scope_matches("arm64", ci_job_name="test-ubuntu-arm64 1/2", platforms=("linux", "ubuntu", "arm64")))
        self.assertFalse(scope_matches("alpine", ci_job_name="test-ubuntu-amd64 1/2", platforms=("linux", "ubuntu", "amd64")))

    def test_checked_in_list_and_ci_wiring(self):
        """Verifies the checked-in known-flaky-tests.tsv, run_tests.sh wiring, and test-job opt-in."""
        list_path = ROOT / CONTRACT["list_relpath"]
        self.assertTrue(list_path.is_file(), f"missing tracked flaky list: {list_path}")
        jobs = canonical_ci_jobs(ROOT)
        self.assertTrue(jobs, "failed to extract CI test jobs from .gitlab-ci.yml")
        parse_flaky_list(list_path.read_text(encoding="utf-8"), root=ROOT, valid_jobs=jobs)

        runner = (ROOT / "run_tests.sh").read_text(encoding="utf-8")
        self.assertIn("known-flaky-tests.tsv", runner, "run_tests.sh must load known-flaky-tests.tsv")
        self.assertIn(CONTRACT["enable_env"], runner, f"run_tests.sh must gate retries on {CONTRACT['enable_env']}")

        for job in ("ubuntu", "alpine", "tsan", "macos"):
            script = ROOT / f"examples/test/docker_test/test-{job}.sh"
            with self.subTest(job=job):
                self.assertIn(f"{CONTRACT['enable_env']}=1", script.read_text(encoding="utf-8"))



class KnownFlakyRunnerBehaviorTest(unittest.TestCase):
    """End-to-end offline subprocess tests of run_tests.sh retry semantics."""

    def _run_with_flaky(self, tree, flaky_path, ci_job="test-jit-ubuntu-amd64", enable="1", jobs="1", **extra):
        env = {
            CONTRACT["enable_env"]: enable,
            CONTRACT["file_env"]: str(flaky_path),
            CONTRACT["job_env"]: ci_job,
            "QORE_TEST_JOBS": str(jobs),
        }
        env.update(extra)
        return tree.run(**env)

    def test_listed_pass_on_retry_serial(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-pass-serial-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(
                tree, "flaky-pass.qtest", fail_until=1,
                extra_header="import os\nassert 'QORE_TEST_RETRY_FLAKY' not in os.environ\n"
                             "assert 'QORE_TEST_FLAKY_FILE' not in os.environ\n",
            )
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1")
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), result.output)
            self.assertRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn(CONTRACT["summary_heading"], result.output)
            self.assertIn(rel, result.output)
            self.assertIn("#9284", result.output)
            self.assertRegex(result.output, r"Passed 1 out of +1 tests\. 0 tests failed\.")
            self.assertIn("TESTING RESULT: Success.", result.output)

    def test_listed_pass_on_retry_parallel(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-pass-parallel-") as d:
            tree = RunnerTree(d)
            rel_flaky, c_flaky, _ = add_counting_test(tree, "flaky-pass.qtest", fail_until=1)
            _, c_ok, _ = add_counting_test(tree, "always-ok.qtest", fail_until=0)
            flaky = write_flaky_file(tree, [f"{rel_flaky}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64 2/2", jobs="2")
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(c_flaky), result.output)
            self.assertEqual(1, read_attempts(c_ok), result.output)
            self.assertRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn(CONTRACT["summary_heading"], result.output)
            self.assertRegex(result.output, r"Passed 2 out of +2 tests\. 0 tests failed\.")
            self.assertIn("TESTING RESULT: Success.", result.output)

    def test_shard_stripped_job_scope_matches(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-shard-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(tree, "sharded-flaky.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{rel}\ttest-ubuntu-arm64\t#9110"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-arm64 2/2", jobs="1")
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), result.output)
            self.assertIn("#9110", result.output)

    def test_listed_fail_twice_fails_job_and_stops_after_two_attempts(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-fail2-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(tree, "always-fails.qtest", fail_until=99)
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), "must retry at most once (2 attempts total): " + result.output)
            self.assertRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn("Failed tests:", result.output)
            self.assertIn(rel, result.output)
            self.assertNotIn(CONTRACT["summary_heading"], result.output)
            self.assertIn("Flaky tests (failed on retry):", result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_unlisted_failure_never_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-unlisted-") as d:
            tree = RunnerTree(d)
            rel_listed, c_listed, _ = add_counting_test(tree, "listed-ok.qtest", fail_until=0)
            rel_unlisted, c_unlisted, _ = add_counting_test(tree, "unlisted-fail.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{rel_listed}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(c_unlisted), "unlisted test must never retry: " + result.output)
            self.assertEqual(1, read_attempts(c_listed), result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn(rel_unlisted, result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_scope_mismatch_never_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-scope-miss-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(tree, "macos-only.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{rel}\ttest-macos\t#9305"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64 1/2", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "scope mismatch must not retry: " + result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_disabled_when_opt_in_env_is_off(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-disabled-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(tree, "flaky-off.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64", enable="0", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "retries must stay off when opt-in env is 0: " + result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_cleanup_only_failure_is_not_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-leak-only-") as directory:
            tree = RunnerTree(directory)
            path, counter, _ = add_counting_test(tree, "leak-only.qtest", leak_on_attempts=(1,))
            flaky = write_flaky_file(tree, [f"{path}\ttest-jit-ubuntu-amd64\t#9284"])
            result = self._run_with_flaky(
                tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1", QORE_TEST_TMP_LEAKS="fail"
            )
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_malformed_job_suffix_does_not_match(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-job-suffix-") as directory:
            tree = RunnerTree(directory)
            path, counter, _ = add_counting_test(tree, "wrong-suffix.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{path}\ttest-jit-ubuntu-amd64\t#9284"])
            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64 2/2 extra", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), result.output)

    def test_retry_gets_fresh_tmpdir_under_tmp_leaks_fail(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-tmpdir-") as d:
            tree = RunnerTree(d)
            rel, counter, tlog = add_counting_test(
                tree, "leak-then-clean.qtest", fail_until=1, leak_on_attempts=(1,)
            )
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = self._run_with_flaky(
                tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1", QORE_TEST_TMP_LEAKS="fail"
            )
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), result.output)
            dirs = [line.strip() for line in tlog.read_text().splitlines() if line.strip()]
            self.assertEqual(2, len(dirs), result.output)
            self.assertNotEqual(dirs[0], dirs[1], "retry must receive a fresh per-attempt TMPDIR")
            marks = re.findall(r"attempt=\d+ mark=(\d+\.\d+)$", result.output, re.M)
            self.assertEqual(len(marks), 2)
            self.assertNotEqual(*marks)


class KnownFlakyWatchdogTest(unittest.TestCase):
    """Watchdog harness errors must never be retried or masked by flaky retry logic."""

    def test_watchdog_error_on_failing_listed_test_is_not_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-wd-fail-") as d:
            tree = RunnerTree(d)
            tree.break_fifo()
            rel, counter, _ = add_counting_test(
                tree, "wd-fail.qtest", fail_until=1, extra_header="# test-timeout: 60\n"
            )
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = tree.run(**{
                CONTRACT["enable_env"]: "1",
                CONTRACT["file_env"]: str(flaky),
                CONTRACT["job_env"]: "test-jit-ubuntu-amd64",
                "QORE_TEST_JOBS": "1",
            })
            self.assertNotEqual(0, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "watchdog error must not trigger flaky retry: " + result.output)
            self.assertIn("WATCHDOG ERROR: the watchdog's event FIFO", result.output)
            self.assertIn("Harness errors: the watchdog of 1 tests failed", result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_watchdog_error_on_passing_listed_test_still_fails_run(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-wd-pass-") as d:
            tree = RunnerTree(d)
            tree.break_fifo()
            rel, counter, _ = add_counting_test(
                tree, "wd-pass.qtest", fail_until=0, extra_header="# test-timeout: 60\n"
            )
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = tree.run(**{
                CONTRACT["enable_env"]: "1",
                CONTRACT["file_env"]: str(flaky),
                CONTRACT["job_env"]: "test-jit-ubuntu-amd64",
                "QORE_TEST_JOBS": "1",
            })
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), result.output)
            self.assertIn("WATCHDOG ERROR: the watchdog's event FIFO", result.output)
            self.assertIn("Harness errors: the watchdog of 1 tests failed", result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_watchdog_error_in_parallel_run_not_masked(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-wd-par-") as d:
            tree = RunnerTree(d)
            tree.break_fifo()
            rel, counter, _ = add_counting_test(
                tree, "wd-par-fail.qtest", fail_until=1, extra_header="# test-timeout: 60\n"
            )
            add_counting_test(tree, "wd-par-ok.qtest", fail_until=0, extra_header="# test-timeout: 60\n")
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])

            result = tree.run(**{
                CONTRACT["enable_env"]: "1",
                CONTRACT["file_env"]: str(flaky),
                CONTRACT["job_env"]: "test-jit-ubuntu-amd64",
                "QORE_TEST_JOBS": "2",
            })
            self.assertNotEqual(0, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "watchdog error in parallel run must not retry: " + result.output)
            self.assertIn("Harness errors: the watchdog of 2 tests failed", result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])
            self.assertIn("TESTING RESULT: Failure.", result.output)


if __name__ == "__main__":
    unittest.main()
