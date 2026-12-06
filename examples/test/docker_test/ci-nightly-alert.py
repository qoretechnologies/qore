#!/usr/bin/env python3
"""Reports a failed nightly pipeline as a GitHub issue (job nightly-security-alert, design/ci-nightly-security.md).

The job runs only in the nightly pipeline (QORE_CI_NIGHTLY=security) and only when the image resolution, the build or
a mode of nightly-security failed.  One issue is open at a time: when an open issue (not a pull request) with the title
TITLE exists, a comment with the failed pipeline is added to it; otherwise an issue with that title is filed, with the
labels bug and QA, assigned to the maintainer.  The script exits with 1 when GitHub cannot be read or written, so the
job fails and the failed pipeline is still seen; the token is never printed.

Environment: GITHUB_ACCESS_TOKEN, REPO_NAME, CI_PIPELINE_URL, CI_COMMIT_SHA, CI_COMMIT_REF_NAME, QORE_CI_NIGHTLY;
QORE_CI_GITHUB_API replaces https://api.github.com and QORE_CI_GITHUB_RETRY_DELAY the 5 seconds between attempts
(examples/test/runner/test_ci_nightly_security.py).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

OWNER = "qoretechnologies"
TITLE = "Nightly CI: the security tests failed"
LABELS = ["bug", "QA"]
ASSIGNEES = ["davidnich"]
# the open issues are read in pages of this size; at most MAX_PAGES pages
PAGE_SIZE = 100
MAX_PAGES = 50
# a GET that fails with no answer or with a server error is tried this many times in all; a POST is sent once, as
# GitHub may have filed the issue or the comment before the answer was lost
ATTEMPTS = 3
TIMEOUT = 30


class GitHubError(Exception):
    pass


def request(api, token, method, path, query=None, body=None):
    """Sends a request to the GitHub API and returns the decoded JSON answer"""
    url = api.rstrip("/") + path
    if query:
        url += "?" + urllib.parse.urlencode(query)
    data = None if body is None else json.dumps(body).encode()
    last = None
    attempts = ATTEMPTS if method == "GET" else 1
    for attempt in range(attempts):
        req = urllib.request.Request(url, data=data, method=method)
        req.add_header("Authorization", "Bearer " + token)
        req.add_header("Accept", "application/vnd.github+json")
        req.add_header("User-Agent", "qore-ci-nightly-alert")
        if data is not None:
            req.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(req, timeout=TIMEOUT) as answer:
                text = answer.read().decode()
                return json.loads(text) if text else None
        except urllib.error.HTTPError as err:
            # a client error (bad token, no permission, unknown repository) is not tried again
            last = "{} {}: HTTP {}".format(method, path, err.code)
            if err.code < 500:
                break
        except (urllib.error.URLError, OSError, ValueError) as err:
            last = "{} {}: {}".format(method, path, err.__class__.__name__)
        if attempt + 1 < attempts:
            time.sleep(float(os.environ.get("QORE_CI_GITHUB_RETRY_DELAY", "5")))
    raise GitHubError(last)


def find_open_issue(api, token, repo):
    """Returns the number of the open issue with the title TITLE, or None"""
    for page in range(1, MAX_PAGES + 1):
        issues = request(api, token, "GET", "/repos/{}/{}/issues".format(OWNER, repo),
                         {"state": "open", "labels": ",".join(LABELS), "per_page": PAGE_SIZE, "page": page})
        if not isinstance(issues, list):
            raise GitHubError("GET issues: the answer is not a list")
        for issue in issues:
            if "pull_request" not in issue and issue.get("title") == TITLE:
                return issue["number"]
        if len(issues) < PAGE_SIZE:
            return None
    raise GitHubError("GET issues: more than {} pages of open issues".format(MAX_PAGES))


def report_text():
    env = os.environ
    pipeline = env.get("CI_PIPELINE_URL", "")
    return ("The nightly pipeline (QORE_CI_NIGHTLY={}) failed on {} {}: {}\n\n"
            "Failed jobs: {}/failures\n\n"
            "The pipeline runs `run_tests.sh -v` over `examples/test/qore/security` in the ast, ir, jit and tiered "
            "execution modes (job `nightly-security`) after `build-ubuntu-amd64`; see `design/ci-nightly-security.md`."
            .format(env.get("QORE_CI_NIGHTLY", ""), env.get("CI_COMMIT_REF_NAME", ""), env.get("CI_COMMIT_SHA", ""),
                    pipeline, pipeline))


def main():
    token = os.environ.get("GITHUB_ACCESS_TOKEN", "")
    repo = os.environ.get("REPO_NAME", "")
    api = os.environ.get("QORE_CI_GITHUB_API", "https://api.github.com")
    if not token:
        print("GITHUB_ACCESS_TOKEN is not set: the failure was not reported", file=sys.stderr)
        return 1
    if not repo:
        print("REPO_NAME is not set: the failure was not reported", file=sys.stderr)
        return 1
    text = report_text()
    try:
        number = find_open_issue(api, token, repo)
        if number is None:
            issue = request(api, token, "POST", "/repos/{}/{}/issues".format(OWNER, repo),
                            body={"title": TITLE, "body": text, "labels": LABELS, "assignees": ASSIGNEES})
            if not isinstance(issue, dict) or "number" not in issue:
                raise GitHubError("POST issues: the answer has no issue number")
            print("filed issue #{}: {}".format(issue["number"], issue.get("html_url")))
        else:
            comment = request(api, token, "POST", "/repos/{}/{}/issues/{}/comments".format(OWNER, repo, number),
                              body={"body": text})
            if not isinstance(comment, dict):
                raise GitHubError("POST comments: the answer is not an object")
            print("commented on the open issue #{}: {}".format(number, comment.get("html_url")))
    except GitHubError as err:
        print("the failure could not be reported: {}".format(err), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
