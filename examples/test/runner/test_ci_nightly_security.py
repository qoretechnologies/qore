#!/usr/bin/env python3
"""The nightly pipeline of the security tests (qore#8628, design/ci-nightly-security.md).

A schedule on develop with the variable QORE_CI_NIGHTLY=security runs resolve-qore-test-base-images,
build-ubuntu-amd64, nightly-security (run_tests.sh -v over examples/test/qore/security in the ast, ir, jit and tiered
modes) and, when one of them failed, nightly-security-alert, which files or comments on a GitHub issue; pipeline-passed
and github-status run as well and post no status.  No other pipeline has the nightly jobs, and the nightly pipeline has
no other job.  These tests evaluate the rules of .gitlab-ci.yml for the pipelines of a push, of the schedule and of a
merge request, and run the scripts of the jobs with stand-ins for test-ubuntu.sh, curl and the GitHub API.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import http.server
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.parse

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_ci_required_status import ci_blocks, needs, NOT_JOBS, MACOS_TRIAL, NIGHTLY_JOBS as ALL_NIGHTLY_JOBS  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
DOCKER_TEST = ROOT / "examples/test/docker_test"
NIGHTLY_SCRIPT = DOCKER_TEST / "ci-nightly-security.sh"
ALERT_SCRIPT = DOCKER_TEST / "ci-nightly-alert.py"
STATUS_SCRIPT = DOCKER_TEST / "ci-github-status.sh"
TEST_UBUNTU = DOCKER_TEST / "test-ubuntu.sh"
MODES = ["ast", "ir", "jit", "tiered"]
ALERT_TITLE = "Nightly CI: the security tests failed"
# the job of the nightly pipeline of the vendors' API documents (design/ci-vendor-api-documents.md)
VENDOR_JOB = "vendor-api-documents"
NIGHTLY_JOBS = ALL_NIGHTLY_JOBS - {VENDOR_JOB}
# the jobs of the nightly pipeline besides NIGHTLY_JOBS
SHARED_JOBS = {"resolve-qore-test-base-images", "build-ubuntu-amd64", "pipeline-passed", "github-status"}

PUSH = {"CI_PIPELINE_SOURCE": "push", "CI_COMMIT_BRANCH": "develop", "CI_COMMIT_REF_PROTECTED": "true",
        "QORE_QMOD_CACHE_RUNNERS": "1"}
BRANCH_PUSH = {"CI_PIPELINE_SOURCE": "push", "CI_COMMIT_BRANCH": "batch/x", "CI_COMMIT_REF_PROTECTED": "false"}
NIGHTLY = {"CI_PIPELINE_SOURCE": "schedule", "CI_COMMIT_BRANCH": "develop", "CI_COMMIT_REF_PROTECTED": "true",
           "QORE_CI_NIGHTLY": "security"}
# a schedule without the variable is an ordinary pipeline
SCHEDULE = {"CI_PIPELINE_SOURCE": "schedule", "CI_COMMIT_BRANCH": "develop", "CI_COMMIT_REF_PROTECTED": "true"}
VENDOR_API = dict(SCHEDULE, QORE_CI_NIGHTLY="vendor-api")
# a schedule with another value of the variable has the jobs of an ordinary pipeline; its first job fails
OTHER_VALUE = dict(SCHEDULE, QORE_CI_NIGHTLY="Security")
MERGE_REQUEST = {"CI_PIPELINE_SOURCE": "merge_request_event", "QORE_CI_NIGHTLY": "security"}


def eval_if(expr, variables):
    """Evaluate variable, equality and regular expression tests joined with &&"""
    expr = expr.strip()
    if expr[:1] == expr[-1:] and expr[:1] in "'\"":
        expr = expr[1:-1]
    result = True
    for term in expr.split("&&"):
        term = term.strip()
        regex = re.fullmatch(r'\$(\w+)\s*(=~|!~)\s*/(.+)/', term)
        if regex:
            matched = re.search(regex[3], variables.get(regex[1], "")) is not None
            result = result and (matched if regex[2] == "=~" else not matched)
            continue
        match = re.fullmatch(r'\$(\w+)(?:\s*(==|!=)\s*"([^"]*)")?', term)
        if not match:
            raise AssertionError("rule condition not understood by the test: " + term)
        value = variables.get(match.group(1), "")
        if match.group(2) is None:
            ok = value != ""
        elif match.group(2) == "==":
            ok = value == match.group(3)
        else:
            ok = value != match.group(3)
        result = result and ok
    return result


class Rules:
    def __init__(self, blocks):
        self.blocks = blocks

    def own_rules(self, name):
        """The rule items of a job or template, with !reference items expanded; None when it has no rules"""
        block = self.blocks[name]
        found = re.search(r"(?m)^  rules:\n((?:    .*\n|      .*\n)+)", block + "\n")
        if not found:
            return None
        items = []
        for item in re.split(r"(?m)^    - ", found.group(1))[1:]:
            ref = re.fullmatch(r"!reference \[([.\w-]+), rules\]\s*", item)
            if ref:
                items += self.own_rules(ref.group(1))
                continue
            fields = dict(re.findall(r"(?m)^(?:      )?(if|when): (.*)$", item))
            items.append(fields)
        return items

    def rules(self, job):
        """The rules that apply to a job: its own, or those of the first template it extends that has rules"""
        own = self.own_rules(job)
        if own is not None:
            return own
        extends = re.search(r"(?m)^  extends: (.+)$", self.blocks[job])
        if extends:
            for name in extends.group(1).strip("[]").split(","):
                rules = self.rules(name.strip())
                if rules is not None:
                    return rules
        return None

    def when(self, job, variables):
        """The when of the job in a pipeline with the variables, or "never" when the job is not in it"""
        rules = self.rules(job)
        if rules is None:
            # a job without rules is in every pipeline but that of a merge request
            if variables.get("CI_PIPELINE_SOURCE") == "merge_request_event":
                return "never"
            own = re.search(r"(?m)^  when: (\w+)$", self.blocks[job])
            return own.group(1) if own else "on_success"
        for rule in rules:
            if "if" not in rule or eval_if(rule["if"], variables):
                return rule.get("when", "on_success")
        return "never"


class NightlyPipelineConfigTest(unittest.TestCase):
    def setUp(self):
        self.text, self.blocks = ci_blocks()
        self.jobs = {name for name in self.blocks if not name.startswith(".") and name not in NOT_JOBS}
        self.rules = Rules(self.blocks)

    def test_workflow(self):
        for branch in ("develop", "batch/pr-ic", "batch/team/fix", "master", "2.x", "1.19.x", "0.8.11.1",
                       "release/3.0"):
            with self.subTest(branch=branch):
                self.assertTrue(self.pipeline(dict(BRANCH_PUSH, CI_COMMIT_BRANCH=branch)))
        for branch in ("fix/10399", "feature/test", "develop-fix", "batch", "batch-fix/x", "2.x-fix", "2ax",
                       "release-fix", "other/batch/x", "bugfix/x", "feat/x", "rpm/x", "asm/x", "worktree-x"):
            with self.subTest(branch=branch):
                push = dict(BRANCH_PUSH, CI_COMMIT_BRANCH=branch)
                self.assertFalse(self.pipeline(push))
                self.assertFalse(self.pipeline(dict(push, QORE_CI_NIGHTLY="vendor-api")))
        for tag in ("release-2.2.1", "qore-cross-repo-2.1.2"):
            self.assertTrue(self.pipeline(dict(CI_PIPELINE_SOURCE="push", CI_COMMIT_TAG=tag)))
        for source in ("schedule", "web", "api", "trigger", "pipeline", "parent_pipeline"):
            with self.subTest(source=source):
                self.assertTrue(self.pipeline(dict(CI_PIPELINE_SOURCE=source, CI_COMMIT_BRANCH="feature/test")))

    def pipeline(self, variables):
        if self.rules.when("workflow", variables) == "never":
            return set()
        return {job for job in self.jobs if self.rules.when(job, variables) != "never"}

    def test_the_jobs_of_each_pipeline(self):
        self.assertLessEqual(NIGHTLY_JOBS | SHARED_JOBS, self.jobs)
        self.assertEqual(NIGHTLY_JOBS | SHARED_JOBS, self.pipeline(NIGHTLY))
        # tree-already-tested runs only for a push to develop
        ordinary = self.jobs - ALL_NIGHTLY_JOBS - MACOS_TRIAL
        for branch in ("batch/pr-ie-20261229", "batch/pr-if-20261229", "batch/pr-ig-20270102",
                       "batch/pr-ii-20261229"):
            with self.subTest(branch=branch):
                self.assertEqual(self.jobs - ALL_NIGHTLY_JOBS - {"tree-already-tested"},
                                 self.pipeline(dict(BRANCH_PUSH, CI_COMMIT_BRANCH=branch)))
        for branch in ("batch/pr-id-20261228", "batch/pr-ih-20261229", "batch/pr-ie-", "batch/pr-ie-20261229-fix",
                       "batch/other/batch/pr-ie-20261229"):
            with self.subTest(branch=branch):
                self.assertEqual(ordinary - {"tree-already-tested"},
                                 self.pipeline(dict(BRANCH_PUSH, CI_COMMIT_BRANCH=branch)))
        self.assertEqual(ordinary, self.pipeline(PUSH))
        self.assertEqual(ordinary - {"tree-already-tested"}, self.pipeline(BRANCH_PUSH))
        self.assertEqual(ordinary - {"tree-already-tested"}, self.pipeline(SCHEDULE))
        self.assertEqual(ordinary - {"tree-already-tested"}, self.pipeline(OTHER_VALUE))
        # the pipeline of the vendors' API documents builds nothing
        self.assertEqual({VENDOR_JOB} | SHARED_JOBS - {"build-ubuntu-amd64"}, self.pipeline(VENDOR_API))
        self.assertEqual(set(), self.pipeline(dict(MERGE_REQUEST, QORE_CI_NIGHTLY="vendor-api")))
        # no merge request pipeline, also with the variable
        self.assertEqual(set(), self.pipeline(MERGE_REQUEST))

    def test_needs_are_in_the_pipeline(self):
        # a job that needs a job that is not in its pipeline makes GitLab refuse the pipeline, unless the need is
        # optional
        for name, variables in (("push", PUSH), ("branch", BRANCH_PUSH), ("nightly", NIGHTLY),
                                ("schedule", SCHEDULE), ("other value", OTHER_VALUE),
                                ("vendor-api", VENDOR_API)):
            jobs = self.pipeline(variables)
            for job in sorted(jobs):
                for needed, fields in needs(self.blocks[job]).items():
                    if not fields["optional"]:
                        with self.subTest(pipeline=name, job=job, needs=needed):
                            self.assertIn(needed, jobs)

    def test_nightly_jobs(self):
        block = self.blocks["nightly-security"]
        self.assertEqual("on_success", self.rules.when("nightly-security", NIGHTLY))
        matrix = re.search(r"(?m)^  parallel:\n    matrix:\n      - QORE_CI_EXEC_MODE: \[([^\]]+)\]\n", block)
        self.assertIsNotNone(matrix)
        self.assertEqual(MODES, [mode.strip() for mode in matrix.group(1).split(",")])
        self.assertEqual({"resolve-qore-test-base-images", "build-ubuntu-amd64"}, set(needs(block)))
        self.assertRegex(block, r"(?m)^  script:\n    - test/docker_test/ci-nightly-security\.sh\n")
        self.assertRegex(block, r"(?m)^  image: \$QORE_TEST_BASE_UBUNTU_AMD64_IMAGE$")
        # it posts no GitHub status and fails the pipeline when it fails
        self.assertNotIn("statuses", block)
        self.assertNotRegex(block, r"(?m)^\s+allow_failure:")
        alert = self.blocks["nightly-security-alert"]
        self.assertEqual("on_failure", self.rules.when("nightly-security-alert", NIGHTLY))
        # it runs when any job of the nightly pipeline before it failed: a failed build skips nightly-security
        self.assertEqual({"resolve-qore-test-base-images", "build-ubuntu-amd64", "nightly-security"},
                         {job for job, fields in needs(alert).items() if not fields["optional"]})
        self.assertRegex(alert, r"(?m)^  script:\n    - python3 -I test/docker_test/ci-nightly-alert\.py\n")
        self.assertRegex(alert, r"(?m)^  stage: \.post$")
        # pipeline-passed does not need the nightly jobs: they are in no other pipeline
        for job in NIGHTLY_JOBS:
            self.assertNotIn(job, needs(self.blocks["pipeline-passed"]))

    def test_mode_options_are_those_of_the_mode_jobs(self):
        with tempfile.TemporaryDirectory(prefix="qore-ci-nightly-") as tmp:
            for mode in MODES:
                with self.subTest(mode=mode):
                    env = run_nightly(Path(tmp), mode)
                    job = self.blocks["test-{}-ubuntu-amd64".format(mode)]
                    opts = re.search(r"(?m)^    QORE_TEST_OPTS: '([^']*)'$", job)
                    self.assertIsNotNone(opts)
                    self.assertEqual(opts.group(1), env["QORE_TEST_OPTS"])
                    timeout = re.search(r'(?m)^    TEST_TIMEOUT: "(\d+)"$', job)
                    self.assertIsNotNone(timeout)
                    self.assertEqual(timeout.group(1), env["TEST_TIMEOUT"])
                    # GitLab's shard variables of the matrix job would make run_tests.sh run a shard of the tests
                    self.assertNotIn("CI_NODE_INDEX", env)
                    self.assertNotIn("CI_NODE_TOTAL", env)
                    self.assertEqual("qore/security", env["QORE_TEST_DIRS"])
                    self.assertEqual("1", env["QORE_CI_RUN_TESTS_VERBOSE"])
                    # every test of the directory runs, also in a mode whose test job leaves some out
                    self.assertNotIn("QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN", env)
                    self.assertTrue((ROOT / "examples/test" / env["QORE_TEST_DIRS"]).is_dir())

    def test_test_ubuntu_passes_verbose(self):
        text = TEST_UBUNTU.read_text()
        self.assertRegex(text, r'(?m)^if \[ "\$\{QORE_CI_RUN_TESTS_VERBOSE:-\}" = "1" \]; then\n'
                               r'    RUN_TESTS_ARGS="-v"\nfi$')
        # the run of every test passes it; the run of the CMake helper tests with Ninja is not in the nightly job
        self.assertRegex(text, r"(?m)^    \./run_tests\.sh \$\{RUN_TESTS_ARGS\}$")


def run_nightly(tmp, mode, extra_env=None):
    """Runs ci-nightly-security.sh with a stand-in test-ubuntu.sh that writes its environment; returns it"""
    work = tmp / mode
    work.mkdir(exist_ok=True)
    script = work / NIGHTLY_SCRIPT.name
    shutil.copy(NIGHTLY_SCRIPT, script)
    out = work / "env.json"
    stand_in = work / "test-ubuntu.sh"
    stand_in.write_text('#!/bin/sh\nexec python3 -I -c "import json, os, sys; '
                        'json.dump(dict(os.environ), open(sys.argv[1], \'w\'))" "{}"\n'.format(out))
    stand_in.chmod(stand_in.stat().st_mode | stat.S_IXUSR)
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "QORE_CI_EXEC_MODE": mode,
           "QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN": "1", "QORE_TEST_OPTS": "-pinherited", "CI_NODE_INDEX": "2",
           "CI_NODE_TOTAL": "4", "TEST_TIMEOUT": "300"}
    env.update(extra_env or {})
    result = subprocess.run(["sh", str(script)], env=env, capture_output=True, text=True, timeout=60)
    if result.returncode != 0:
        raise AssertionError("ci-nightly-security.sh failed: {}".format(result.stderr))
    return json.loads(out.read_text())


class NightlyScriptTest(unittest.TestCase):
    def test_bad_mode(self):
        with tempfile.TemporaryDirectory(prefix="qore-ci-nightly-") as tmp:
            for mode in ("", "default", "AST", "jit --x"):
                with self.subTest(mode=mode):
                    marker = Path(tmp) / "ran"
                    work = Path(tmp) / "work"
                    work.mkdir(exist_ok=True)
                    shutil.copy(NIGHTLY_SCRIPT, work / NIGHTLY_SCRIPT.name)
                    (work / "test-ubuntu.sh").write_text("#!/bin/sh\ntouch {}\n".format(marker))
                    (work / "test-ubuntu.sh").chmod(0o755)
                    result = subprocess.run(["sh", str(work / NIGHTLY_SCRIPT.name)],
                                            env={"PATH": os.environ.get("PATH", "/usr/bin:/bin"),
                                                 "QORE_CI_EXEC_MODE": mode},
                                            capture_output=True, text=True, timeout=60)
                    self.assertEqual(2, result.returncode)
                    self.assertIn("QORE_CI_EXEC_MODE must be ast, ir, jit or tiered", result.stderr)
                    self.assertFalse(marker.exists(), "the tests ran with a bad mode")


class NightlyStatusTest(unittest.TestCase):
    def test_nightly_posts_no_status(self):
        with tempfile.TemporaryDirectory(prefix="qore-ci-nightly-status-") as tmp:
            tmp = Path(tmp)
            log = tmp / "curl.log"
            curl = tmp / "curl"
            curl.write_text('#!/bin/sh\necho "$@" >> "{}"\n'.format(log))
            curl.chmod(0o755)
            env = {"PATH": "{}:{}".format(tmp, os.environ.get("PATH", "/usr/bin:/bin")), "REPO_NAME": "qore",
                   "CI_COMMIT_SHA": "0123abcd", "CI_PIPELINE_URL": "https://ci/p/8", "GITHUB_ACCESS_TOKEN": "tok",
                   "QORE_CI_NIGHTLY": "security"}
            for value in ("security", "vendor-api", "Security", "vendor-api ", "1"):
                for mode in ("pending", "passed", "final"):
                    with self.subTest(value=value, mode=mode):
                        result = subprocess.run(["sh", str(STATUS_SCRIPT), mode], cwd=tmp,
                                                env=dict(env, QORE_CI_NIGHTLY=value), capture_output=True, text=True,
                                                timeout=60)
                        if value in ("security", "vendor-api"):
                            self.assertEqual(0, result.returncode, result.stderr)
                            self.assertIn("nightly pipeline (QORE_CI_NIGHTLY={})".format(value), result.stdout)
                        else:
                            # a schedule with a wrong value fails: its first job runs the script
                            self.assertEqual(2, result.returncode)
                            self.assertIn("QORE_CI_NIGHTLY must be security, vendor-api or not set", result.stderr)
                        self.assertFalse(log.exists(), "a status was posted")
                        self.assertFalse((tmp / "ci-pipeline-passed").exists())
            # a pipeline without the variable posts its status
            result = subprocess.run(["sh", str(STATUS_SCRIPT), "pending"], cwd=tmp,
                                    env=dict(env, QORE_CI_NIGHTLY=""), capture_output=True, text=True,
                                    timeout=60)
            self.assertEqual(0, result.returncode, result.stderr)
            self.assertIn("statuses/0123abcd", log.read_text())
            log.unlink()
            # a bad mode is still refused
            result = subprocess.run(["sh", str(STATUS_SCRIPT), "success"], cwd=tmp, env=env,
                                    capture_output=True, text=True, timeout=60)
            self.assertEqual(2, result.returncode)
            self.assertIn("usage:", result.stderr)


class StandInGitHub(http.server.ThreadingHTTPServer):
    """Answers the requests of ci-nightly-alert.py from a script of answers and records them"""

    def __init__(self, answers):
        super().__init__(("127.0.0.1", 0), StandInHandler)
        self.answers = list(answers)
        self.requests = []
        self.lock = threading.Lock()


class StandInHandler(http.server.BaseHTTPRequestHandler):
    def answer(self):
        length = int(self.headers.get("Content-Length") or 0)
        body = json.loads(self.rfile.read(length)) if length else None
        url = urllib.parse.urlsplit(self.path)
        with self.server.lock:
            self.server.requests.append({"method": self.command, "path": url.path,
                                         "query": dict(urllib.parse.parse_qsl(url.query)), "body": body,
                                         "auth": self.headers.get("Authorization")})
            status, payload = self.server.answers.pop(0) if self.server.answers else (599, None)
        data = json.dumps(payload).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = answer
    do_POST = answer

    def log_message(self, *args):
        pass


class NightlyAlertTest(unittest.TestCase):
    TOKEN = "stand-in-token-8628"

    def run_alert(self, answers, env=None):
        server = StandInGitHub(answers)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            environment = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "GITHUB_ACCESS_TOKEN": self.TOKEN,
                           "REPO_NAME": "qore", "CI_PIPELINE_URL": "https://ci/mirror/qore/-/pipelines/90001",
                           "CI_COMMIT_SHA": "0123abcd", "CI_COMMIT_REF_NAME": "develop",
                           "QORE_CI_NIGHTLY": "security",
                           "QORE_CI_GITHUB_API": "http://127.0.0.1:{}".format(server.server_address[1]),
                           "QORE_CI_GITHUB_RETRY_DELAY": "0"}
            environment.update(env or {})
            result = subprocess.run([sys.executable, "-I", str(ALERT_SCRIPT)], env=environment,
                                    capture_output=True, text=True, timeout=120)
        finally:
            server.shutdown()
            server.server_close()
            thread.join()
        self.assertNotIn(self.TOKEN, result.stdout + result.stderr)
        return result, server.requests

    def check_list_request(self, request, page):
        self.assertEqual("GET", request["method"])
        self.assertEqual("/repos/qoretechnologies/qore/issues", request["path"])
        self.assertEqual({"state": "open", "labels": "bug,QA", "per_page": "100", "page": str(page)},
                         request["query"])
        self.assertEqual("Bearer " + self.TOKEN, request["auth"])

    def test_files_an_issue(self):
        others = [{"number": 10, "title": "something else"}]
        result, requests = self.run_alert([(200, others), (201, {"number": 501, "html_url": "https://gh/501"})])
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("filed issue #501", result.stdout)
        self.assertEqual(2, len(requests))
        self.check_list_request(requests[0], 1)
        post = requests[1]
        self.assertEqual(("POST", "/repos/qoretechnologies/qore/issues"), (post["method"], post["path"]))
        self.assertEqual(ALERT_TITLE, post["body"]["title"])
        self.assertEqual(["bug", "QA"], post["body"]["labels"])
        self.assertEqual(["davidnich"], post["body"]["assignees"])
        self.assertIn("https://ci/mirror/qore/-/pipelines/90001/failures", post["body"]["body"])
        self.assertIn("develop 0123abcd", post["body"]["body"])

    def test_comments_on_the_open_issue(self):
        # the first page is full, so the second is read; a pull request with the title is not the issue
        page1 = [{"number": n, "title": "issue {}".format(n)} for n in range(1, 100)]
        page1.append({"number": 300, "title": ALERT_TITLE, "pull_request": {}})
        page2 = [{"number": 77, "title": ALERT_TITLE}]
        result, requests = self.run_alert([(200, page1), (200, page2),
                                           (201, {"id": 9, "html_url": "https://gh/77#c9"})])
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("commented on the open issue #77", result.stdout)
        self.assertEqual(3, len(requests))
        self.check_list_request(requests[0], 1)
        self.check_list_request(requests[1], 2)
        post = requests[2]
        self.assertEqual(("POST", "/repos/qoretechnologies/qore/issues/77/comments"), (post["method"], post["path"]))
        self.assertIn("https://ci/mirror/qore/-/pipelines/90001", post["body"]["body"])

    def test_client_error_is_not_retried(self):
        result, requests = self.run_alert([(401, {"message": "Bad credentials"})])
        self.assertEqual(1, result.returncode)
        self.assertIn("the failure could not be reported: GET /repos/qoretechnologies/qore/issues: HTTP 401",
                      result.stderr)
        self.assertEqual(1, len(requests))

    def test_server_error_is_retried(self):
        result, requests = self.run_alert([(502, None), (503, None), (200, []), (201, {"number": 8})])
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(["GET", "GET", "GET", "POST"], [r["method"] for r in requests])
        # three attempts in all
        result, requests = self.run_alert([(500, None)] * 3)
        self.assertEqual(1, result.returncode)
        self.assertIn("HTTP 500", result.stderr)
        self.assertEqual(3, len(requests))

    def test_post_is_not_retried(self):
        # GitHub may have filed the issue before the answer was lost: a second POST could file a second one
        result, requests = self.run_alert([(200, []), (502, None)])
        self.assertEqual(1, result.returncode)
        self.assertIn("POST /repos/qoretechnologies/qore/issues: HTTP 502", result.stderr)
        self.assertEqual(["GET", "POST"], [r["method"] for r in requests])

    def test_bad_answers(self):
        result, _ = self.run_alert([(200, {"message": "not a list"})])
        self.assertEqual(1, result.returncode)
        self.assertIn("the answer is not a list", result.stderr)
        result, _ = self.run_alert([(200, []), (201, [])])
        self.assertEqual(1, result.returncode)
        self.assertIn("the answer has no issue number", result.stderr)

    def test_no_token(self):
        result, requests = self.run_alert([], env={"GITHUB_ACCESS_TOKEN": ""})
        self.assertEqual(1, result.returncode)
        self.assertIn("GITHUB_ACCESS_TOKEN is not set", result.stderr)
        self.assertEqual([], requests)


class TreeAlreadyTestedTest(unittest.TestCase):
    """tree-already-tested.sh ends the jobs of a pipeline only for a tree that the pipeline of a push has passed"""

    # answers as GitLab does: the pipelines of the commit with the status and the source that the address names
    CURL = """#!{python}
import json, os, sys, urllib.parse
query = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(sys.argv[-1]).query))
print(json.dumps([p for p in json.loads(os.environ["PIPELINES"])
                  if all(p[key] == query[key] for key in ("sha", "status", "source") if key in query)],
                 separators=(",", ":")))
"""

    def check(self, *pipelines):
        """Returns the variables written for the head of a repository with the given (source, status) pipelines"""
        with tempfile.TemporaryDirectory(prefix="qore-tree-tested-") as tmp:
            env = {"PATH": tmp + ":" + os.environ["PATH"], "HOME": tmp, "GIT_CONFIG_NOSYSTEM": "1"}
            curl = Path(tmp, "curl")
            curl.write_text(self.CURL.replace("{python}", sys.executable))
            curl.chmod(0o755)
            repo = Path(tmp, "repo")
            repo.mkdir()

            def run(*command):
                return subprocess.run(command, cwd=repo, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                      text=True, check=True, timeout=60).stdout

            run("git", "init", "-q")
            run("git", "-c", "user.name=t", "-c", "user.email=t@localhost", "commit", "-q", "--allow-empty", "-m", "x")
            sha = run("git", "rev-parse", "HEAD").strip()
            env.update(CI_API_V4_URL="http://127.0.0.1:9/api/v4", CI_PROJECT_ID="1", CI_JOB_TOKEN="x",
                       CI_PIPELINE_ID="100", PIPELINES=json.dumps(
                           [{"id": 200 + i, "sha": sha, "status": status, "source": source}
                            for i, (source, status) in enumerate(pipelines)]))
            out = run("sh", str(DOCKER_TEST / "tree-already-tested.sh"))
            lines = (repo / "tree-tested.env").read_text().splitlines()
            return dict(line.split("=", 1) for line in lines), sha, out

    def test_only_a_push_counts(self):
        for pipelines in ((), (("schedule", "success"),), (("web", "success"),), (("api", "success"),),
                          (("push", "failed"), ("schedule", "success"))):
            with self.subTest(pipelines=pipelines):
                variables, _, out = self.check(*pipelines)
                self.assertEqual({"QORE_TREE_TESTED_CHECKED": "1"}, variables)
                self.assertIn("running the full pipeline", out)

    def test_the_pipeline_of_a_push_counts(self):
        variables, sha, out = self.check(("schedule", "success"), ("push", "success"))
        self.assertEqual({"QORE_TREE_TESTED_CHECKED": "1", "QORE_TREE_TESTED_IN": "201",
                          "QORE_TREE_TESTED_SHA": sha}, variables)
        self.assertIn("already passed in pipeline 201", out)


if __name__ == "__main__":
    unittest.main()
