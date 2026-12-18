#!/usr/bin/env python3
# -*- mode: python -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Tests tree-already-tested.sh and tree-tested-skip.sh with temporary git repositories and a stand-in curl that
# answers the GitLab and GitHub API calls from a response table.
#
#   python3 -I examples/test/docker_test/test_tree_already_tested.py

import json
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
CHECK = os.path.join(HERE, "tree-already-tested.sh")
SKIP = os.path.join(HERE, "tree-tested-skip.sh")

# the stand-in curl: logs its arguments and answers from $FAKE_CURL_RESPONSES ("job:<sha>" / "private:<sha>" ->
# {"rc": exit code, "body": output}); a request with no entry fails like curl -f on an HTTP error
FAKE_CURL = r'''#!/usr/bin/env python3
import json, os, re, sys
args = sys.argv[1:]
with open(os.environ["FAKE_CURL_LOG"], "a") as f:
    f.write(json.dumps(args) + "\n")
url = next((a for a in args if a.startswith("http")), "")
kind = "job" if any(a.startswith("JOB-TOKEN:") for a in args) else \
    "private" if any(a.startswith("PRIVATE-TOKEN:") for a in args) else "other"
m = re.search(r"sha=([0-9a-f]+)", url)
key = "%s:%s" % (kind, m.group(1) if m else "")
resp = json.loads(os.environ.get("FAKE_CURL_RESPONSES", "{}")).get(key)
if kind == "other":
    sys.exit(0)
if resp is None:
    sys.exit(22)
sys.stdout.write(resp.get("body", ""))
sys.exit(resp.get("rc", 0))
'''


def git(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), check=True, capture_output=True,
                          text=True).stdout.strip()


class TreeTestBase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.bin = os.path.join(self.tmp, "bin")
        os.mkdir(self.bin)
        with open(os.path.join(self.bin, "curl"), "w") as f:
            f.write(FAKE_CURL)
        os.chmod(os.path.join(self.bin, "curl"), 0o755)
        self.log = os.path.join(self.tmp, "curl.log")
        self.repo = os.path.join(self.tmp, "repo")
        os.mkdir(self.repo)
        git(self.repo, "init", "-q", "-b", "2.x")
        git(self.repo, "config", "user.email", "ci@example.invalid")
        git(self.repo, "config", "user.name", "ci")
        self.commit("a", "1")

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def commit(self, name, content):
        with open(os.path.join(self.repo, name), "w") as f:
            f.write(content)
        git(self.repo, "add", name)
        git(self.repo, "commit", "-q", "-m", name + content)
        return git(self.repo, "rev-parse", "HEAD")

    def env(self, responses=None, **extra):
        env = {
            "PATH": self.bin + os.pathsep + os.environ["PATH"],
            "HOME": self.tmp,
            "FAKE_CURL_LOG": self.log,
            "FAKE_CURL_RESPONSES": json.dumps(responses or {}),
            "CI_API_V4_URL": "https://gitlab.example.invalid/api/v4",
            "CI_PROJECT_ID": "42",
            "CI_PIPELINE_ID": "1000",
            "CI_JOB_TOKEN": "jobtoken",
        }
        env.update(extra)
        return {k: v for k, v in env.items() if v is not None}

    def curl_calls(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as f:
            return [json.loads(line) for line in f]


class TreeAlreadyTestedTest(TreeTestBase):
    def run_check(self, env):
        p = subprocess.run(["sh", CHECK], cwd=self.repo, env=env, capture_output=True, text=True)
        self.assertEqual(0, p.returncode, p.stdout + p.stderr)
        with open(os.path.join(self.repo, "tree-tested.env")) as f:
            report = dict(line.split("=", 1) for line in f.read().splitlines())
        return report, p.stdout

    def merge_up_to_date_pr(self):
        """makes a merge commit of an up-to-date PR branch; returns (merge, pr_head)"""
        git(self.repo, "checkout", "-q", "-b", "pr")
        pr_head = self.commit("b", "2")
        git(self.repo, "checkout", "-q", "2.x")
        git(self.repo, "merge", "-q", "--no-ff", "-m", "merge", "pr")
        merge = git(self.repo, "rev-parse", "HEAD")
        self.assertEqual(git(self.repo, "rev-parse", "HEAD^{tree}"), git(self.repo, "rev-parse", pr_head + "^{tree}"))
        return merge, pr_head

    def test_merge_of_passed_pr_head_is_skipped(self):
        merge, pr_head = self.merge_up_to_date_pr()
        report, out = self.run_check(self.env({
            "job:" + merge: {"body": "[]"},
            "job:" + pr_head: {"body": '[{"id":80267,"iid":5,"sha":"%s","status":"success"}]' % pr_head},
        }))
        self.assertEqual("80267", report.get("QORE_TREE_TESTED_IN"))
        self.assertEqual(pr_head, report.get("QORE_TREE_TESTED_SHA"))
        self.assertIn("already passed in pipeline 80267", out)
        # the merge commit is checked first, then the parent with the same tree; the first parent is not a candidate
        urls = [next(a for a in c if a.startswith("http")) for c in self.curl_calls()]
        self.assertEqual(2, len(urls))
        self.assertIn("sha=" + merge, urls[0])
        self.assertIn("sha=" + pr_head, urls[1])
        self.assertTrue(all("status=success" in u for u in urls))

    def test_commit_with_own_passed_pipeline_is_skipped(self):
        head = git(self.repo, "rev-parse", "HEAD")
        report, _ = self.run_check(self.env({"job:" + head: {"body": '[{"id":999,"status":"success"}]'}}))
        self.assertEqual("999", report.get("QORE_TREE_TESTED_IN"))
        self.assertEqual(head, report.get("QORE_TREE_TESTED_SHA"))

    def test_current_pipeline_is_ignored(self):
        head = git(self.repo, "rev-parse", "HEAD")
        report, out = self.run_check(self.env({"job:" + head: {"body": '[{"id":1000,"status":"success"}]'}}))
        self.assertNotIn("QORE_TREE_TESTED_IN", report)
        self.assertIn("has no successful pipeline", out)

    def test_new_tree_runs_full_pipeline(self):
        # a merge that changes the tree (the PR was not up to date) has no candidate parent
        git(self.repo, "checkout", "-q", "-b", "pr")
        pr_head = self.commit("b", "2")
        git(self.repo, "checkout", "-q", "2.x")
        self.commit("c", "3")
        git(self.repo, "merge", "-q", "--no-ff", "-m", "merge", "pr")
        merge = git(self.repo, "rev-parse", "HEAD")
        report, out = self.run_check(self.env({
            "job:" + merge: {"body": "[]"},
            "job:" + pr_head: {"body": '[{"id":5,"status":"success"}]'},
        }))
        self.assertEqual({"QORE_TREE_TESTED_CHECKED": "1"}, report)
        self.assertIn("has no successful pipeline", out)
        self.assertEqual(1, len(self.curl_calls()))

    def test_no_api_runs_full_pipeline(self):
        report, out = self.run_check(self.env(CI_API_V4_URL=None))
        self.assertEqual({"QORE_TREE_TESTED_CHECKED": "1"}, report)
        self.assertIn("the GitLab API is not known", out)
        self.assertEqual([], self.curl_calls())

    def test_api_error_runs_full_pipeline(self):
        report, out = self.run_check(self.env({}))
        self.assertEqual({"QORE_TREE_TESTED_CHECKED": "1"}, report)
        self.assertIn("cannot read the pipelines", out)

    def test_partial_output_of_failed_request_is_not_used(self):
        head = git(self.repo, "rev-parse", "HEAD")
        report, out = self.run_check(self.env({"job:" + head: {"rc": 18, "body": '[{"id":12'}}))
        self.assertNotIn("QORE_TREE_TESTED_IN", report)
        self.assertIn("cannot read the pipelines", out)

    def test_read_api_token_fallback(self):
        head = git(self.repo, "rev-parse", "HEAD")
        report, _ = self.run_check(self.env({"private:" + head: {"body": '[{"id":77,"status":"success"}]'}},
                                            QORE_CI_READ_API_TOKEN="readtoken"))
        self.assertEqual("77", report.get("QORE_TREE_TESTED_IN"))
        kinds = ["JOB-TOKEN: jobtoken" in c for c in self.curl_calls()]
        self.assertEqual([True, False], kinds)

    def test_tokens_are_not_traced(self):
        head = git(self.repo, "rev-parse", "HEAD")
        p = subprocess.run(["sh", "-x", CHECK], cwd=self.repo, capture_output=True, text=True,
                           env=self.env({"job:" + head: {"body": "[]"}}))
        self.assertEqual(0, p.returncode)
        self.assertNotIn("jobtoken", p.stdout + p.stderr)


class TreeTestedSkipTest(TreeTestBase):
    def source_skip(self, env):
        # the job's script continues after sourcing only when the tree must be tested
        p = subprocess.run(["sh", "-c", '. "$1"; echo CONTINUED', "sh", SKIP], cwd=self.repo, env=env,
                           capture_output=True, text=True)
        self.assertEqual(0, p.returncode, p.stdout + p.stderr)
        return p.stdout

    def test_tested_tree_ends_job_and_reports_success(self):
        out = self.source_skip(self.env(QORE_TREE_TESTED_IN="80267", QORE_TREE_TESTED_SHA="abc",
                                        GITHUB_ACCESS_TOKEN="ghtoken", REPO_NAME="qore", CI_COMMIT_SHA="def",
                                        CI_PROJECT_URL="https://gitlab.example.invalid/mirror/qore"))
        self.assertNotIn("CONTINUED", out)
        self.assertIn("https://gitlab.example.invalid/mirror/qore/-/pipelines/80267", out)
        calls = self.curl_calls()
        self.assertEqual(1, len(calls))
        call = calls[0]
        self.assertIn("https://api.github.com/repos/qoretechnologies/qore/statuses/def", call)
        self.assertIn("--max-time", call)
        body = json.loads(call[call.index("-d") + 1])
        self.assertEqual({"state": "success", "context": "qore", "description": "tree tested in pipeline 80267",
                          "target_url": "https://gitlab.example.invalid/mirror/qore/-/pipelines/80267"}, body)

    def test_tested_tree_without_github_token_posts_nothing(self):
        out = self.source_skip(self.env(QORE_TREE_TESTED_IN="80267", GITHUB_ACCESS_TOKEN=None))
        self.assertNotIn("CONTINUED", out)
        self.assertEqual([], self.curl_calls())

    def test_untested_tree_continues(self):
        out = self.source_skip(self.env(GITHUB_ACCESS_TOKEN="ghtoken"))
        self.assertIn("CONTINUED", out)
        self.assertEqual([], self.curl_calls())

    def test_failed_status_report_does_not_fail_job(self):
        # the stand-in curl fails for an unknown GitHub request only when told to; make every call fail
        with open(os.path.join(self.bin, "curl"), "w") as f:
            f.write("#!/bin/sh\nexit 28\n")
        out = self.source_skip(self.env(QORE_TREE_TESTED_IN="1", GITHUB_ACCESS_TOKEN="ghtoken"))
        self.assertNotIn("CONTINUED", out)


if __name__ == "__main__":
    unittest.main()
