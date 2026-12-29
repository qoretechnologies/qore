# CI: the nightly run of the security tests

Copyright (C) 2026 Qore Technologies, s.r.o.

## Purpose

The security tests (`examples/test/qore/security`: sandboxing, parse-option and functional-domain restrictions,
provenance) also run in the ordinary pipelines, where `run_tests.sh` prints only a test's failures.  A failure that
occurs now and then, or a regression that a change in another area causes, should be visible with its full output
from the night it first happened.  So once a night a pipeline on `develop` runs every security test with
`run_tests.sh -v` (one line per test case) in each execution mode that the compiled code paths use: `ast`, `ir`, `jit`
and `tiered` (qore#8628).

## The nightly pipeline

A GitLab pipeline schedule of the project `mirror/qore` runs on `develop` with the variable
`QORE_CI_NIGHTLY=security`; its pipeline source is `schedule`.  `.gitlab-ci.yml` keys every rule on the variable:

| Job | In the nightly pipeline | What it does there |
|---|---|---|
| `resolve-qore-test-base-images` | yes | resolves the image tags to digests, as in every pipeline |
| `build-ubuntu-amd64` | yes | the debug build that the tests use, as in every pipeline |
| `nightly-security` | only there | `parallel: matrix` over `QORE_CI_EXEC_MODE`: `ast`, `ir`, `jit`, `tiered` (four jobs) |
| `nightly-security-alert` | only there | `when: on_failure`: reports a failure as a GitHub issue |
| `pipeline-passed`, `github-status` | yes | post no GitHub status (see below) |
| every other job | no | extends `.not-nightly`, or begins its own rules with the same rule |

- `.not-nightly` leaves a job out of a merge request pipeline (as for a job without rules) and out of the nightly
  pipeline; the build and test jobs of `.qmod-cache`, whose rules choose the runner, begin their own rules with
  `if: $QORE_CI_NIGHTLY == "security"` / `when: never` followed by `!reference [.qmod-cache, rules]`.  Since rules can leave them
  out, `pipeline-passed` needs them as optional (`test_ci_required_status.py`).
- `nightly-security` runs `test/docker_test/ci-nightly-security.sh`, which sets the options of the mode's test job
  (`test-<mode>-ubuntu-amd64`: `-penable-debug --exec-mode=<mode>`, with `--ir-fallback-warn` for `ir` and the JIT
  thresholds for `tiered`) and its time limit per test (`TEST_TIMEOUT=600`), `QORE_TEST_DIRS=qore/security` and
  `QORE_CI_RUN_TESTS_VERBOSE=1`, unsets `CI_NODE_INDEX` and `CI_NODE_TOTAL` (GitLab sets them in each job of a
  matrix, and `run_tests.sh` would then run only that shard of the tests), and runs
  `test-ubuntu.sh`, which passes `-v` to `run_tests.sh` when that variable is `1`.  It also runs the harness tests whose
  checks all run in child processes with their own modes, which the mode jobs of the ordinary pipeline leave to the
  default-mode jobs.  The build of `build-ubuntu-amd64` is a debug build, so the tests run with debugging enabled.
- The commit of a nightly pipeline already has a pipeline of its own, whose result is the required GitHub status of
  the commit.  `ci-github-status.sh` therefore posts nothing when `QORE_CI_NIGHTLY` is set (`pending`, `passed` and
  `final` all end at once), and the nightly jobs post no per-job status.
- No merge request pipeline has the nightly jobs, also when the variable is set, and a schedule without the variable
  is an ordinary pipeline.  The variable has one other value, `vendor-api`, for the nightly pipeline of the vendors' API
  documents ([ci-vendor-api-documents.md](ci-vendor-api-documents.md)).  With any other value `ci-github-status.sh`
  fails and posts nothing, so the first job (`resolve-qore-test-base-images`) fails and no build or test runs.  `tree-already-tested` runs only for a push, and counts
  only the pipelines of pushes: a nightly pipeline that passed never stands for the tests of its commit.  So the nightly pipeline always tests the tree.

## Alerting

- `nightly-security-alert` runs when the image resolution, the build or a mode of `nightly-security` failed (a failed
  build skips `nightly-security`, so the alert job needs all three).  `test/docker_test/ci-nightly-alert.py` looks for
  an open issue (not a pull request) titled "Nightly CI: the security tests failed" among the open issues with the
  labels `bug` and `QA`: it comments on that issue with the pipeline, or files one with those labels, assigned to the
  maintainer.  One issue is open at a time; closing it after the fix starts a new one at the next failure.  It uses
  `GITHUB_ACCESS_TOKEN`; a read is tried three times in all after a server error or a failed connection, a client
  error is not retried, and a write (filing or commenting) is sent once, as GitHub may have done it before the answer
  was lost.  The job fails when it cannot read or write GitHub.  The token must be allowed to write issues and to set
  labels and assignees (an account without push access gets an issue without them, and the next failure files another
  one): check it with the first failure, or with a manual run of the script, before relying on the schedule.
- The batch coordinator (`cuttah/qore-batches`) is alerted by its own daemon, which reads the pipelines of `mirror/qore`
  with glab and reports a failed nightly pipeline: a pipeline of `develop` whose source is `schedule` and that has the
  job `nightly-security`, or one listed by `GET projects/mirror%2Fqore/pipeline_schedules/<id>/pipelines`.  The
  variable of a schedule is not a variable of its pipelines (`GET .../pipelines/<id>/variables` does not list it), so
  it cannot be the key.  CI itself has no access to the agent fleet.

## Load

The nightly pipeline is one build and four test jobs on the Kubernetes runners (`k8s`, `amd64`), nothing on macOS or
arm64.  The GitLab runners have no job priority, so the schedule runs at night (02:30 Europe/Prague), when no batch
pipeline is expected; a batch pipeline that starts then waits for runner capacity as for any other pipeline.

## The schedule

Created with glab once the change is in `develop` (owner: the Qore CI maintainer):

```
glab api --method POST projects/mirror%2Fqore/pipeline_schedules \
    -f description="nightly security tests (qore#8628)" -f ref=develop \
    -f cron="30 2 * * *" -f cron_timezone="Europe/Prague" -f active=true
glab api --method POST projects/mirror%2Fqore/pipeline_schedules/<id>/variables \
    -f key=QORE_CI_NIGHTLY -f value=security
```

To run the nightly pipeline at once: "Run pipeline" on the schedule, or a pipeline of `develop` with the variable
`QORE_CI_NIGHTLY=security` (source `web`: the coordinator's daemon reports only scheduled ones).

## Tests

`examples/test/runner/test_ci_nightly_security.py` evaluates the rules of `.gitlab-ci.yml` for a push to `develop`, a
push to another branch, the nightly schedule, a schedule without the variable and a merge request, and checks the jobs
of each pipeline and that every job a job needs is in its pipeline; it checks that the options of each mode are those
of the mode's test job, runs `ci-github-status.sh` with the variable set against a stand-in curl, and runs
`ci-nightly-alert.py` against a stand-in GitHub API (filing, commenting on the open issue across pages, pull requests
with the title, retries, client errors, bad answers, no token).
