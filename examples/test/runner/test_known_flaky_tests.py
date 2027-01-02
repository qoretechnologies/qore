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
import subprocess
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
    "never_retry_relpath": "examples/test/runner/never-retry-patterns.txt",
    "enable_env": "QORE_TEST_RETRY_FLAKY",
    "file_env": "QORE_TEST_FLAKY_FILE",
    "never_retry_env": "QORE_TEST_NEVER_RETRY_FILE",
    "artifact_env": "QORE_TEST_RETRY_ARTIFACT",
    "job_env": "CI_JOB_NAME",
    "retry_banner_re": re.compile(r"^RETRY: .+, first attempt exited \d+$", re.M),
    "retry_issue_banner_re": re.compile(r"^RETRY: .+ \(#\d+\), first attempt exited \d+$", re.M),
    "summary_heading": "Passed on the second attempt:",
    "failed_summary_heading": "Failed on the second attempt:",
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


def add_counting_test(
    tree,
    rel_name,
    fail_until=0,
    leak_on_attempts=(),
    extra_header="",
    directory="tests",
    fail_exit=1,
    attempt1_stdout="",
    attempt1_stderr="",
):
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
        if attempt == 1 and {attempt1_stdout!r}:
            print({attempt1_stdout!r}, flush=True)
        if attempt == 1 and {attempt1_stderr!r}:
            print({attempt1_stderr!r}, file=sys.stderr, flush=True)
        print(f"fixture {rel_name} attempt={{attempt}} mark={{os.environ.get('QORE_TEST_PROCESS_MARK')}}", flush=True)
        sys.exit({int(fail_exit)} if attempt <= {int(fail_until)} else 0)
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

        for job in ("ubuntu", "alpine", "macos"):
            script = ROOT / f"examples/test/docker_test/test-{job}.sh"
            text = script.read_text(encoding="utf-8")
            with self.subTest(job=job):
                self.assertIn(f"{CONTRACT['enable_env']}=1", text)
                self.assertIn(f"{CONTRACT['artifact_env']}=", text)

        tsan_script = (ROOT / "examples/test/docker_test/test-tsan.sh").read_text(encoding="utf-8")
        self.assertNotIn(f"{CONTRACT['enable_env']}=1", tsan_script,
                         "ThreadSanitizer job must not enable retries")

        ci_yml = (ROOT / ".gitlab-ci.yml").read_text(encoding="utf-8")
        self.assertIn("- passed-on-retry.txt", ci_yml)

    def test_never_retry_patterns_valid_and_match_repo_tests(self):
        """Every pattern in never-retry-patterns.txt must be a valid regex and match at least one repo .qtest."""
        pat_path = ROOT / CONTRACT["never_retry_relpath"]
        self.assertTrue(pat_path.is_file(), f"missing never-retry pattern list: {pat_path}")
        patterns = [
            ln.strip() for ln in pat_path.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.lstrip().startswith("#")
        ]
        self.assertTrue(patterns, "never-retry-patterns.txt must not be empty")

        # Validate Python regex compilation (converting POSIX [:alnum:] to \w-compatible class for check)
        compiled = []
        for pat in patterns:
            py_pat = pat.replace("[:alnum:]", "A-Za-z0-9")
            try:
                compiled.append((pat, re.compile(py_pat)))
            except re.error as exc:
                self.fail(f"invalid regex in never-retry-patterns.txt: {pat!r}: {exc}")

        matched = {pat: False for pat, _ in compiled}
        for qtest in (ROOT / "examples" / "test").rglob("*.qtest"):
            if all(matched.values()):
                break
            text = qtest.read_text(encoding="utf-8", errors="replace")
            for pat, rx in compiled:
                if not matched[pat] and rx.search(text):
                    matched[pat] = True

        unmatched = [pat for pat, hit in matched.items() if not hit]
        self.assertEqual([], unmatched, f"stale never-retry patterns matched no .qtest in examples/test/: {unmatched}")



class KnownFlakyRunnerBehaviorTest(unittest.TestCase):
    """End-to-end offline subprocess tests of run_tests.sh retry semantics."""

    def _run_with_flaky(self, tree, flaky_path, ci_job="test-jit-ubuntu-amd64", enable="1", jobs="1", **extra):
        env = {
            CONTRACT["enable_env"]: enable,
            CONTRACT["file_env"]: str(flaky_path),
            CONTRACT["never_retry_env"]: str(ROOT / CONTRACT["never_retry_relpath"]),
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
                attempt1_stdout="FIRST_ATTEMPT_DIAGNOSTIC_LINE",
                extra_header="import os\nassert 'QORE_TEST_RETRY_FLAKY' not in os.environ\n"
                             "assert 'QORE_TEST_FLAKY_FILE' not in os.environ\n"
                             "assert 'QORE_TEST_RETRY_ARTIFACT' not in os.environ\n",
            )
            flaky = write_flaky_file(tree, [f"{rel}\ttest-jit-ubuntu-amd64\t#9284"])
            artifact = tree.root / "passed-on-retry.txt"

            result = self._run_with_flaky(
                tree, flaky, ci_job="test-jit-ubuntu-amd64", jobs="1",
                **{CONTRACT["artifact_env"]: str(artifact)},
            )
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), result.output)
            self.assertRegex(result.output, CONTRACT["retry_issue_banner_re"])
            self.assertIn("FIRST_ATTEMPT_DIAGNOSTIC_LINE", result.output)
            self.assertIn(CONTRACT["summary_heading"], result.output)
            self.assertIn(rel, result.output)
            self.assertIn("#9284", result.output)
            self.assertTrue(artifact.is_file())
            self.assertIn(f"{rel} (#9284)", artifact.read_text(encoding="utf-8"))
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
            self.assertIn(CONTRACT["failed_summary_heading"], result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)

    def test_unlisted_ordinary_failure_passes_on_retry_serial_and_parallel(self):
        for jobs in ("1", "2"):
            with self.subTest(jobs=jobs), tempfile.TemporaryDirectory(prefix="qore-retry-unlisted-") as d:
                tree = RunnerTree(d)
                rel, counter, _ = add_counting_test(
                    tree, "ordinary-flaky.qtest", fail_until=1,
                    attempt1_stdout="Assertion failure at ordinary-flaky.qtest:42",
                )
                flaky = write_flaky_file(tree, [])
                artifact = tree.root / "passed-on-retry.txt"

                result = self._run_with_flaky(
                    tree, flaky, ci_job="test-ubuntu-amd64 1/2", jobs=jobs,
                    **{CONTRACT["artifact_env"]: str(artifact)},
                )
                self.assertEqual(0, result.returncode, result.output)
                self.assertEqual(2, read_attempts(counter), result.output)
                self.assertRegex(result.output, rf"(?m)^RETRY: (?:\./)?{re.escape(rel)}, first attempt exited 1$")
                self.assertIn("Assertion failure at ordinary-flaky.qtest:42", result.output)
                self.assertIn(CONTRACT["summary_heading"], result.output)
                art_lines = [ln.lstrip("./") for ln in artifact.read_text(encoding="utf-8").splitlines() if ln.strip()]
                self.assertEqual([rel], art_lines)
                self.assertIn("TESTING RESULT: Success.", result.output)

    def test_local_default_unset_never_retries(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-local-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(tree, "local-fail.qtest", fail_until=1)
            result = tree.run(QORE_TEST_JOBS="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_security_directory_never_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-secdir-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(
                tree, "sec-check.qtest", fail_until=1, directory="examples/test/qore/security"
            )
            flaky = write_flaky_file(tree, [])
            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "security test must never retry: " + result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_retry_never_marker_never_retried(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-marker-") as d:
            tree = RunnerTree(d)
            rel, counter, _ = add_counting_test(
                tree, "marked-never.qtest", fail_until=1, extra_header="# test-retry: never\n"
            )
            flaky = write_flaky_file(tree, [])
            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "# test-retry: never must never retry: " + result.output)
            self.assertIn("not repeated: marked # test-retry: never", result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_never_retry_pattern_groups_not_retried(self):
        samples = [
            ("sandbox", "# uses SandboxManager\n"),
            ("memory_limits", "# tests setMemoryLimit\n"),
            ("rights", "# tests PO_NO_NETWORK\n"),
            ("signin", "# tests oauth2_grant_type\n"),
        ]
        for group, comment in samples:
            with self.subTest(group=group), tempfile.TemporaryDirectory(prefix=f"qore-retry-pat-{group}-") as d:
                tree = RunnerTree(d)
                _, counter, _ = add_counting_test(
                    tree, f"pat-{group}.qtest", fail_until=1, extra_header=comment
                )
                flaky = write_flaky_file(tree, [])
                result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), f"{group} pattern must not retry: {result.output}")
                self.assertIn("not repeated: sandbox, memory limits, rights, or sign-in", result.output)
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_missing_or_empty_never_retry_patterns_fails_closed(self):
        for kind in ("missing", "empty"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory(prefix=f"qore-retry-nolist-{kind}-") as d:
                tree = RunnerTree(d)
                _, counter, _ = add_counting_test(tree, "ordinary.qtest", fail_until=1)
                flaky = write_flaky_file(tree, [])
                pat_file = tree.root / "no-patterns.txt"
                if kind == "empty":
                    pat_file.write_text("# comments only\n\n", encoding="utf-8")
                result = self._run_with_flaky(
                    tree, flaky, ci_job="test-ubuntu-amd64", jobs="1",
                    **{CONTRACT["never_retry_env"]: str(pat_file)},
                )
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), f"{kind} pattern list must fail closed: {result.output}")
                self.assertIn("not repeated: never-retry pattern list is missing or empty", result.output)
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_sibling_helper_file_matching_never_retry_blocks_retry(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-sibling-") as d:
            tree = RunnerTree(d)
            # Shard .qtest has no never-retry pattern itself, but includes a sibling .qc that uses SandboxManager
            rel, counter, _ = add_counting_test(
                tree, "shard-1.qtest", fail_until=1, extra_header="# %include ShardHelper.qc\n"
            )
            helper = (tree.root / rel).parent / "ShardHelper.qc"
            helper.write_text("# helper uses SandboxManager\n", encoding="utf-8")
            flaky = write_flaky_file(tree, [])
            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "sandbox helper .qc must block retry: " + result.output)
            self.assertIn("not repeated: sandbox, memory limits, rights, or sign-in", result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_leading_slash_and_qm_helper_files_block_retry(self):
        cases = [
            ("leading-slash-qr", '# string p = get_script_dir() + "/helper.qr";\n', "helper.qr"),
            ("sibling-qm", '# %requires ./HelperMod.qm\n', "HelperMod.qm"),
        ]
        for label, header, helper_name in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory(prefix=f"qore-retry-{label}-") as d:
                tree = RunnerTree(d)
                rel, counter, _ = add_counting_test(
                    tree, f"{label}.qtest", fail_until=1, extra_header=header
                )
                helper = (tree.root / rel).parent / helper_name
                helper.write_text("# helper uses SandboxManager\n", encoding="utf-8")
                flaky = write_flaky_file(tree, [])
                result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), f"{label} helper must block retry: " + result.output)
                self.assertIn("not repeated: sandbox, memory limits, rights, or sign-in", result.output)
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_real_tree_helper_and_security_tests_are_never_retried(self):
        """Regression guard over the real tree: security-dir, leading-slash helper, and .qm helper tests."""
        runner_src = (ROOT / "run_tests.sh").read_text(encoding="utf-8")
        m = re.search(
            r"(?ms)^retry_file_matches_never_retry\(\)\s*\{.*?^\}$",
            runner_src,
        )
        self.assertIsNotNone(m, "retry_file_matches_never_retry() not found in run_tests.sh")
        fn_src = m.group(0)
        pat_file = ROOT / "examples/test/runner/never-retry-patterns.txt"
        self.assertTrue(pat_file.is_file(), f"missing {pat_file}")
        # Build compiled non-comment pattern file the same way run_tests.sh does
        pats = [
            line for line in pat_file.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.lstrip().startswith("#")
        ]
        self.assertTrue(pats)
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", delete=False) as tf:
            tf.write("\n".join(pats) + "\n")
            compiled_pat = tf.name
        try:
            cases = [
                ("security-dir", "examples/test/qore/security/caller-creation/caller-creation-compiled.qtest"),
                ("leading-slash-helper", "examples/test/qlib/HttpServer/HttpServerStopRestrictedCaller-1.qtest"),
                ("qm-helper", "examples/test/module-cpp-api/pending-class/pending-class-scoped-concurrent.qtest"),
            ]
            for label, rel in cases:
                with self.subTest(label=label, rel=rel):
                    full = ROOT / rel
                    self.assertTrue(full.is_file(), f"missing real-tree test {rel}")
                    proc = subprocess.run(
                        ["sh", "-c", f'{fn_src}\nNEVER_RETRY_PATTERNS="$1"\nretry_file_matches_never_retry "$2"',
                         "sh", compiled_pat, str(full)],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(0, proc.returncode,
                                     f"{rel} ({label}) must match never-retry: {proc.stdout}{proc.stderr}")
        finally:
            os.unlink(compiled_pat)

    def test_modules_that_require_each_other_are_read_once(self):
        """Files that name each other with "./" are each read once, and a pattern in any of them is found."""
        runner_src = (ROOT / "run_tests.sh").read_text(encoding="utf-8")
        m = re.search(r"(?ms)^retry_file_matches_never_retry\(\)\s*\{.*?^\}$", runner_src)
        self.assertIsNotNone(m, "retry_file_matches_never_retry() not found in run_tests.sh")
        # (label, text of the last module, status: 0 = never repeated, 1 = may be repeated)
        cases = [
            ("no pattern", "", 1),
            ("pattern in the last module", "# uses SandboxManager\n", 0),
            ("module in a directory that is not there", "%requires ./missing/Gone.qm\n", 0),
        ]
        for label, text, status in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory(prefix="qore-retry-cycle-") as d:
                # also with a space in the path
                root = Path(d) / "a b"
                (root / "sub").mkdir(parents=True)
                (root / "patterns").write_text("SandboxManager\n", encoding="utf-8")
                (root / "cycle.qtest").write_text("%requires ./One.qm\n%requires ./sub/Two.qm\n", encoding="utf-8")
                (root / "One.qm").write_text("%requires ./One.qm\n%requires ./sub/../sub/Two.qm\n", encoding="utf-8")
                (root / "sub" / "Two.qm").write_text("%requires ../One.qm\n" + text, encoding="utf-8")
                for name in ("cycle.qtest", "./cycle.qtest", str(root / "cycle.qtest")):
                    proc = subprocess.run(
                        ["sh", "-c", f'{m.group(0)}\nNEVER_RETRY_PATTERNS="$1"\nretry_file_matches_never_retry "$2"',
                         "sh", str(root / "patterns"), name],
                        cwd=root, capture_output=True, text=True, check=False, timeout=20,
                    )
                    self.assertEqual(status, proc.returncode, f"{label}: {name}: {proc.stdout}{proc.stderr}")

    def test_unreadable_named_helper_file_fails_closed(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-missing-helper-") as d:
            tree = RunnerTree(d)
            _, counter, _ = add_counting_test(
                tree, "missing-helper.qtest", fail_until=1,
                extra_header='"""\n%include MissingHelper.qc\n"""\n',
            )
            flaky = write_flaky_file(tree, [])
            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "unreadable named helper must fail closed: " + result.output)
            self.assertIn("not repeated: sandbox, memory limits, rights, or sign-in", result.output)

    def test_broken_never_retry_pattern_fails_closed(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-badpat-") as d:
            tree = RunnerTree(d)
            _, counter, _ = add_counting_test(tree, "ordinary.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [])
            bad_pat = tree.root / "broken-patterns.txt"
            bad_pat.write_text("[unclosed-bracket\n", encoding="utf-8")
            result = self._run_with_flaky(
                tree, flaky, ci_job="test-ubuntu-amd64", jobs="1",
                **{CONTRACT["never_retry_env"]: str(bad_pat)},
            )
            self.assertEqual(1, result.returncode, result.output)
            self.assertEqual(1, read_attempts(counter), "broken regex pattern must fail closed: " + result.output)
            self.assertIn("not repeated: sandbox, memory limits, rights, or sign-in", result.output)
            self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_memory_sanitizer_and_assertion_findings_never_retried(self):
        findings = [
            ("valgrind", "==1234== Invalid read of size 8 (valgrind)"),
            ("asan", "ERROR: AddressSanitizer: heap-use-after-free"),
            ("tsan", "WARNING: ThreadSanitizer: data race"),
            ("lsan", "ERROR: LeakSanitizer: detected memory leaks"),
            ("memory", "unhandled QORE System exception: MEMORY-LIMIT-EXCEEDED"),
            ("cpp_assert_glibc", "qore: lib/foo.cpp:42: Assertion `x > 0' failed."),
            ("cpp_assert_musl", "Assertion failed: x > 0 (lib/foo.cpp:42)"),
            ("qore_assert", "ASSERTION-ERROR: invariant broken"),
            ("child_crash_134", "Expected: 0, Actual: 134"),
            ("child_crash_139", "Expected: 0, Actual: 139"),
        ]
        for name, line in findings:
            with self.subTest(finding=name), tempfile.TemporaryDirectory(prefix=f"qore-retry-mem-{name}-") as d:
                tree = RunnerTree(d)
                rel, counter, _ = add_counting_test(
                    tree, f"mem-{name}.qtest", fail_until=1, attempt1_stderr=line
                )
                flaky = write_flaky_file(tree, [])
                result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), f"{name} finding must not retry: {result.output}")
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_tsan_job_never_retried(self):
        for env_extra, ci_job in (
            ({}, "test-tsan-ubuntu-amd64"),
            ({"TSAN_OPTIONS": "halt_on_error=1"}, "test-ubuntu-amd64"),
        ):
            with self.subTest(ci_job=ci_job, extra=env_extra), tempfile.TemporaryDirectory(prefix="qore-retry-tsan-") as d:
                tree = RunnerTree(d)
                rel, counter, _ = add_counting_test(tree, "tsan-fail.qtest", fail_until=1)
                flaky = write_flaky_file(tree, [])
                result = self._run_with_flaky(tree, flaky, ci_job=ci_job, jobs="1", **env_extra)
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), "TSan job must never retry: " + result.output)
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

    def test_four_failures_stops_retrying(self):
        with tempfile.TemporaryDirectory(prefix="qore-retry-four-") as d:
            tree = RunnerTree(d)
            counters = []
            for idx in range(1, 5):
                _, c, _ = add_counting_test(tree, f"fail-{idx}.qtest", fail_until=99)
                counters.append(c)
            flaky = write_flaky_file(tree, [])
            result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
            self.assertEqual(4, result.returncode, result.output)
            attempts = [read_attempts(c) for c in counters]
            self.assertEqual([2, 2, 2, 1], attempts,
                             "first 3 failing files retry once, 4th failing file must not retry: " + result.output)

    def test_exit_ge_124_never_retried(self):
        for code in (124, 139):
            with self.subTest(code=code), tempfile.TemporaryDirectory(prefix=f"qore-retry-exit-{code}-") as d:
                tree = RunnerTree(d)
                rel, counter, _ = add_counting_test(tree, f"crash-{code}.qtest", fail_until=1, fail_exit=code)
                flaky = write_flaky_file(tree, [])
                result = self._run_with_flaky(tree, flaky, ci_job="test-ubuntu-amd64", jobs="1")
                self.assertEqual(1, result.returncode, result.output)
                self.assertEqual(1, read_attempts(counter), f"exit {code} must not retry: {result.output}")
                self.assertNotRegex(result.output, CONTRACT["retry_banner_re"])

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

    def test_malformed_job_suffix_does_not_match_flaky_issue(self):
        with tempfile.TemporaryDirectory(prefix="qore-flaky-job-suffix-") as directory:
            tree = RunnerTree(directory)
            path, counter, _ = add_counting_test(tree, "wrong-suffix.qtest", fail_until=1)
            flaky = write_flaky_file(tree, [f"{path}\ttest-jit-ubuntu-amd64\t#9284"])
            result = self._run_with_flaky(tree, flaky, ci_job="test-jit-ubuntu-amd64 2/2 extra", jobs="1")
            self.assertEqual(0, result.returncode, result.output)
            self.assertEqual(2, read_attempts(counter), result.output)
            self.assertNotIn("#9284", result.output)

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
