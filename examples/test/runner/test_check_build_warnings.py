#!/usr/bin/env python3
"""Exercise test/docker_test/check-build-warnings.py, which reports the compiler warnings in Qore's own sources from the
build logs of the CI build jobs, and the check-build-warnings job of .gitlab-ci.yml that runs it (qore#7757).

The job must show warnings as a warning, not a failure: it exits with WARNINGS_FOUND (3), which the job allows, so the
pipeline passes with a warning; any other failure of the check is a failure.  The cases parse sample logs (warnings in
Qore's sources, in bundled third-party code and in system headers, and none), and fetch the logs from a stand-in GitLab
API as the job does.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import http.server
import io
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "test/docker_test/check-build-warnings.py"
CI = ROOT / ".gitlab-ci.yml"

spec = importlib.util.spec_from_file_location("check_build_warnings", SCRIPT)
cbw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cbw)

SRC = "/builds/mirror/qore"

# a log with warnings in Qore's own sources, in a generated qpp .cpp, in third-party code and in a system header
SAMPLE_LOG = f"""[ 10%] Building CXX object CMakeFiles/libqore.dir/lib/ql_debug.cpp.o
In file included from {SRC}/include/qore/intern/QC_HttpClientConnection.h:36,
                 from {SRC}/lib/ql_debug.cpp:40:
{SRC}/lib/ql_debug.cpp:785:37: warning: 'visibility' attribute ignored [-Wattributes]
  785 |     DLLLOCAL DbgCompletionRejectOp(QoreObject* sock_obj, QorePromise* promise, std::string err,
{SRC}/lib/ql_debug.cpp:785:37: warning: 'visibility' attribute ignored [-Wattributes]
{SRC}/lib/thread.cpp:6192:26: warning: format not a string literal and no format arguments [-Wformat-security]
{SRC}/build/QC_AsyncIoController.cpp:101:37: warning: 'visibility' attribute ignored [-Wattributes]
{SRC}/build/_deps/ngtcp2-src/lib/ngtcp2_conn.c:42:5: warning: unused variable 'x' [-Wunused-variable]
{SRC}/modules/ngtcp2/lib/foo.c:7: warning: something [-Wpedantic]
/usr/include/c++/14/bits/stl_vector.h:1100:7: warning: deprecated thing [-Wdeprecated]
{SRC}/lib/QoreLib.cpp:10:1: note: in expansion of macro
ld: warning: creating DT_TEXTREL in a PIE
{SRC}/lib/QoreLib.cpp:12: warning: a warning without a flag
"""


MACOS_SRC = "/private/var/tmp/builds/mirror/qore"

# a log of the macOS job (clang), whose first line names the source directory of its runner (ci-build-log.sh)
CLANG_LOG = f"""qore-ci-build-log source-dir={MACOS_SRC}
[ 20%] Building CXX object CMakeFiles/libqore.dir/lib/QoreLib.cpp.o
{MACOS_SRC}/lib/QoreLib.cpp:5:10: warning: unused variable 'x' [-Wunused-variable]
    5 |     int x = 0;
      |         ^
{MACOS_SRC}/include/qore/intern/QoreLibIntern.h:77:3: warning: 'f' overrides a member function but is not marked \
'override' [-Winconsistent-missing-override]
/Applications/Xcode.app/Contents/Developer/usr/include/c++/v1/vector:10:2: warning: deprecated [-Wdeprecated]
{MACOS_SRC}/build/_deps/nghttp3-src/lib/nghttp3_conn.c:9:1: warning: unused function [-Wunused-function]
1 warning generated.
ld: warning: object file was built for newer macOS version than being linked
"""


class ParseTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="qore-cbw-")
        self.addCleanup(self.tmp.cleanup)
        self.source = Path(self.tmp.name)
        (self.source / "lib").mkdir()
        (self.source / "lib" / "QC_AsyncIoController.qpp").write_text("")

    def test_own_sources_only(self):
        warnings = cbw.parse_log(SAMPLE_LOG, SRC, str(self.source))
        self.assertEqual([
            ("lib/ql_debug.cpp", 785, "-Wattributes"),
            ("lib/thread.cpp", 6192, "-Wformat-security"),
            ("lib/QC_AsyncIoController.qpp", 101, "-Wattributes"),
            ("lib/QoreLib.cpp", 12, ""),
        ], [(w["file"], w["line"], w["flag"]) for w in warnings])

    def test_no_warnings(self):
        log = f"[100%] Built target qore\n{SRC}/lib/QoreLib.cpp:10:1: note: something\n"
        self.assertEqual([], cbw.parse_log(log, SRC, str(self.source)))

    def test_clang_log_with_its_source_dir(self):
        # the header's source directory, not the one given (the checking job's), is the build's
        warnings = cbw.parse_log(CLANG_LOG, SRC, str(self.source))
        self.assertEqual([
            ("lib/QoreLib.cpp", 5, "-Wunused-variable"),
            ("include/qore/intern/QoreLibIntern.h", 77, "-Winconsistent-missing-override"),
        ], [(w["file"], w["line"], w["flag"]) for w in warnings])

    def test_relative_paths(self):
        log = "lib/QoreLib.cpp:3:4: warning: relative [-Wshadow]\n"
        self.assertEqual([("lib/QoreLib.cpp", 3)],
                         [(w["file"], w["line"]) for w in cbw.parse_log(log, SRC, str(self.source))])

    def test_main_exit_codes(self):
        with_warnings = self.source / "with.log"
        with_warnings.write_text(SAMPLE_LOG)
        clean = self.source / "clean.log"
        clean.write_text("[100%] Built target qore\n")
        report = self.source / "report.txt"
        args = ["--log-source-dir", SRC, "--source-dir", str(self.source), "--report", str(report),
                "--memory-report", str(self.source / "compile-memory.txt")]
        with mock.patch("sys.stdout"):
            self.assertEqual(cbw.WARNINGS_FOUND, cbw.main(args + ["--log", f"ubuntu-amd64={with_warnings}",
                                                                  "--log", f"alpine-amd64={clean}"]))
        text = report.read_text()
        self.assertIn("ubuntu-amd64: lib/ql_debug.cpp:785 [-Wattributes]", text)
        self.assertNotIn("ngtcp2", text)
        self.assertNotIn("alpine-amd64", text)
        data = json.loads(report.with_suffix(".json").read_text())
        self.assertEqual([], data["alpine-amd64"])
        self.assertEqual(4, len(data["ubuntu-amd64"]))
        with mock.patch("sys.stdout"):
            self.assertEqual(0, cbw.main(args + ["--log", f"alpine-amd64={clean}"]))
            # a build that was skipped has no log: nothing to check
            self.assertEqual(0, cbw.main(args + ["--log", f"ubuntu-arm64={self.source / 'missing.log'}"]))
        with mock.patch("sys.stderr"):
            self.assertEqual(2, cbw.main(args))
            self.assertEqual(2, cbw.main(args + ["--log", "no-equals-sign"]))


class GitLab:
    """A stand-in GitLab API: the jobs of a pipeline and the build.log of their artifacts"""
    def __init__(self, jobs, logs, job_token_allowed=True, private_trace=False):
        self.jobs = jobs
        self.logs = logs
        self.job_token_allowed = job_token_allowed
        self.requests = []
        api = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                api.requests.append((self.path, self.headers.get("JOB-TOKEN"), self.headers.get("PRIVATE-TOKEN")))
                if self.headers.get("JOB-TOKEN") and not api.job_token_allowed:
                    self.send_response(403)
                    self.end_headers()
                    return
                m = re.match(r"^/api/v4/projects/7/pipelines/99/jobs\?per_page=100&page=(\d+)$", self.path)
                if m:
                    body = json.dumps(api.jobs if m.group(1) == "1" else []).encode()
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(body)
                    return
                m = re.match(r"^/api/v4/projects/7/jobs/(\d+)/artifacts/(.+)$", self.path)
                if m and (int(m.group(1)), m.group(2)) in api.logs:
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(api.logs[(int(m.group(1)), m.group(2))].encode())
                    return
                m = re.fullmatch(r"/api/v4/projects/7/jobs/(\d+)/trace", self.path)
                if (m and (int(m[1]), "trace") in api.logs
                        and (not private_trace or self.headers.get("PRIVATE-TOKEN"))):
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(api.logs[int(m[1]), "trace"].encode())
                    return
                self.send_response(404)
                self.end_headers()

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def url(self):
        return f"http://127.0.0.1:{self.server.server_address[1]}/api/v4"

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class FetchTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="qore-cbw-fetch-")
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def run_fetch(self, api, env_extra=None):
        env = {"CI_API_V4_URL": api.url(), "CI_PROJECT_ID": "7", "CI_PIPELINE_ID": "99", "CI_JOB_TOKEN": "jt",
               "CI_PROJECT_DIR": SRC}
        env.update(env_extra or {})
        report = self.dir / "report.txt"
        self.stdout = io.StringIO()
        self.stderr = io.StringIO()
        with mock.patch.dict(os.environ, env), mock.patch("sys.stdout", self.stdout), \
                mock.patch("sys.stderr", self.stderr):
            # the tokens are only the ones that the test gives: a CI job has QORE_CI_READ_API_TOKEN set, and the
            # checker would take it (patch.dict restores it on exit)
            for name in ("QORE_CI_READ_API_TOKEN",):
                if name not in env:
                    os.environ.pop(name, None)
            return cbw.main(["--fetch", "--download-dir", str(self.dir / "logs"), "--report", str(report),
                             "--memory-report", str(self.dir / "compile-memory.txt")]), report

    def test_fetch_reports_each_platform(self):
        jobs = [
            {"id": 1, "name": "build-ubuntu-amd64", "status": "success"},
            {"id": 2, "name": "build-ubuntu-arm64", "status": "success"},
            {"id": 3, "name": "build-alpine-amd64", "status": "failed"},
            # skipped by tree-tested-skip.sh: it succeeded without a log
            {"id": 4, "name": "build-alpine-arm64", "status": "success"},
            {"id": 5, "name": "test-ubuntu-amd64", "status": "success"},
            # the macOS job failed in its tests, after its build: its log is checked
            {"id": 6, "name": "test-macos", "status": "failed"},
            {"id": 7, "name": "check-build-separate-units", "status": "success"},
            # the gcc release build: a warning that only its optimizations find
            {"id": 8, "name": "build-perf", "status": "success"},
        ]
        logs = {(1, "build/build.log"): SAMPLE_LOG, (2, "build/build.log"): "[100%] Built target qore\n",
                (6, "build/build.log"): CLANG_LOG,
                (7, "build-separate-units/build.log"):
                    f"{SRC}/include/qore/intern/QoreHttp1ClientConnection.h:76:7: warning: 'Http1ClientConnection' "
                    "declared with greater visibility than the type of its field [-Wattributes]\n",
                (8, "build/build.log"):
                    f"qore-ci-build-log source-dir={SRC}\n"
                    f"{SRC}/lib/QuicPollOperations.cpp:648:9: warning: unused variable 'count' [-Wunused-variable]\n"}
        api = GitLab(jobs, logs)
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api)
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        data = json.loads(report.with_suffix(".json").read_text())
        self.assertEqual({"ubuntu-amd64-debug", "ubuntu-arm64-clang-debug", "macos-release",
                          "ubuntu-amd64-non-scu-debug", "ubuntu-amd64-release"}, set(data))
        self.assertEqual([], data["ubuntu-arm64-clang-debug"])
        self.assertEqual(["lib/QoreLib.cpp", "include/qore/intern/QoreLibIntern.h"],
                         [w["file"] for w in data["macos-release"]])
        self.assertEqual(["include/qore/intern/QoreHttp1ClientConnection.h"],
                         [w["file"] for w in data["ubuntu-amd64-non-scu-debug"]])
        self.assertEqual([("lib/QuicPollOperations.cpp", 648, "-Wunused-variable")],
                         [(w["file"], w["line"], w["flag"]) for w in data["ubuntu-amd64-release"]])
        text = report.read_text()
        self.assertIn("ubuntu-amd64-release: lib/QuicPollOperations.cpp:648 [-Wunused-variable]", text)
        self.assertTrue(all(r[1] == "jt" for r in api.requests))

    def test_missing_failed_macos_shard_names_the_shard(self):
        api = GitLab([{"id": 6, "name": "test-macos 1/2", "status": "failed"},
                      {"id": 7, "name": "test-macos 2/2", "status": "success"}],
                     {(6, "trace"): "section_start:1:step_script\n=== Installing Rust toolchain ===\n"
                                    "section_end:2:step_script\nERROR: Job failed: exit status 1\n",
                      (7, "build/build.log"): CLANG_LOG})
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api)
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        self.assertIn("missing build log(s) from failed build job(s): macos-release-1 (test-macos 1/2)",
                      self.stdout.getvalue())
        data = json.loads(report.with_suffix(".json").read_text())
        self.assertEqual(2, len(data["macos-release-2"]))

    def test_macos_trace_when_runner_cannot_upload(self):
        src = "/var/tmp/builds/mirror/qore"
        prefix = "2026-12-03T11:34:18.498654Z 01O "
        warning = f"{src}/lib/QoreLib.cpp:17:4: warning: missing case [-Wswitch]"
        lines = ["=== Building Qore on macOS ===", f"-- Build files have been written to: {src}/build",
                 "\x1b[33m" + warning + "\x1b[0m", warning,
                 "/opt/homebrew/include/x.h:4:5: warning: unrelated [-Wswitch]",
                 "=== Running Tests ===", f"{src}/lib/test.cpp:9:1: warning: from a test [-Wswitch]",
                 "Missing gitlab-runner. Uploading artifacts is disabled."]
        api = GitLab([{"id": 6, "name": "test-macos", "status": "success"}],
                     {(6, "trace"): "".join(prefix + line + "\n" for line in lines)}, private_trace=True)
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api, {"QORE_CI_READ_API_TOKEN": "rt"})
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        self.assertEqual([("jt", None), (None, "rt")], [(job, private) for path, job, private in api.requests
                                                      if path.endswith("/trace")])
        expected = {"file": "lib/QoreLib.cpp", "line": 17, "flag": "-Wswitch", "message": "missing case"}
        self.assertEqual({"macos-release": [expected]}, json.loads(report.with_suffix(".json").read_text()))

    def test_macos_failed_checkout_and_retry(self):
        # The runner can join a section marker to the stdout continuation prefix without a space.
        setup = (b"00O+section_start:123:get_sources\r\x1b[0KGetting source from Git repository\n"
                 b"01E Process exited with status 128\n00O section_end:124:get_sources\n")
        end = b"00O ERROR: Job failed: exit status 128\n"
        with mock.patch("sys.stdout"):
            self.assertIsNone(cbw.macos_trace_log(setup + end, "failed"))
        for tail in (b"", b"00O+section_start:125:get_sources\n" + end,
                     b"00O+section_start:125:step_script\n" + end):
            with self.subTest(tail=tail), self.assertRaisesRegex(ValueError, "incomplete warning inventory"):
                cbw.macos_trace_log(setup + tail, "failed")

    def test_macos_failed_before_compile(self):
        for name, output in (
                ("brew", "=== Installing missing Homebrew package: eigen ===\nError: fetch failed\n"),
                ("rust", "=== Installing Rust toolchain ===\ncurl: download failed\n"),
                ("configure", "=== Building Qore on macOS ===\nCMake Error: missing package\n"
                              "-- Configuring incomplete, errors occurred!\n")):
            with self.subTest(name=name):
                trace = ("section_start:123:step_script\n" + output + "section_end:124:step_script\n"
                         "section_start:125:cleanup_file_variables\nsection_end:126:cleanup_file_variables\n"
                         "ERROR: Job failed: exit status 1\n")
                api = GitLab([{"id": 6, "name": "test-macos", "status": "failed"}], {(6, "trace"): trace})
                self.addCleanup(api.close)
                rc, report = self.run_fetch(api)
                self.assertEqual(0, rc)
                self.assertIn("failed before the compiler log was available", self.stdout.getvalue())
                self.assertEqual({}, json.loads(report.with_suffix(".json").read_text()))

    def test_macos_incomplete_trace(self):
        build = ("=== Building Qore on macOS ===\n"
                 f"-- Build files have been written to: {MACOS_SRC}/build\n"
                 f"{MACOS_SRC}/lib/thread.cpp:9:1: warning: missing case [-Wswitch]\n")
        notice = "2026-12-03T11:34:18.498654Z 00O \x1b[31;1mJob's log exceeded limit of 4194304 bytes.\x1b[0m\n"
        for name, trace, reason in (
                ("empty", "", "empty"),
                ("whitespace", " \r\n", "empty"),
                ("cut off during compilation", build, "build-end marker"),
                ("lost build start", "lib/thread.cpp:9:1: warning: missing case\n=== Running Tests ===\n",
                 "build-end marker"),
                ("failed script after compilation started", "section_start:123:step_script\n" + build
                 + "section_end:124:step_script\nERROR: Job failed: exit status 1\n", "build-end marker"),
                ("compile output without configure directory", "section_start:123:step_script\n"
                 "=== Building Qore on macOS ===\n[1/3] Building CXX object foo.o\n"
                 "section_end:124:step_script\nERROR: Job failed: exit status 1\n", "build-end marker"),
                ("runner log limit", build + notice + "=== Running Tests ===\n", "log limit"),
                ("missing build directory", "=== Building Qore on macOS ===\n=== Running Tests ===\n",
                 "build directory")):
            for status in ("failed", "success"):
                with self.subTest(name=name, status=status):
                    api = GitLab([{"id": 6, "name": "test-macos", "status": status}], {(6, "trace"): trace})
                    self.addCleanup(api.close)
                    rc, report = self.run_fetch(api)
                    self.assertEqual(1, rc)
                    self.assertIn("macos-release: incomplete warning inventory", self.stderr.getvalue())
                    self.assertIn(reason, self.stderr.getvalue())
                    self.assertFalse(report.with_suffix(".json").exists())

    def test_macos_completed_failed_build(self):
        # The logged build command emitted its end (ci-build-log.sh: a failed build, a build that wrote no exit status,
        # or a build whose log file is incomplete, whose output the trace still has), so its compiler output in the
        # trace is complete.
        for end in ("the build failed (exit code 2)", "the build did not end normally (it wrote no exit status)",
                    "the build log is incomplete (tee exit 1)"):
            with self.subTest(end=end):
                trace = ("=== Building Qore on macOS ===\n"
                         f"-- Build files have been written to: {MACOS_SRC}/build\n"
                         f"{MACOS_SRC}/lib/thread.cpp:9:1: warning: missing case [-Wswitch]\n"
                         f"{end}: cmake --build {MACOS_SRC}/build --parallel 4\n"
                         "Job's log exceeded limit of 4194304 bytes.\n")
                api = GitLab([{"id": 6, "name": "test-macos", "status": "failed"}], {(6, "trace"): trace})
                self.addCleanup(api.close)
                rc, report = self.run_fetch(api)
                self.assertEqual(cbw.WARNINGS_FOUND, rc, end)
                data = json.loads(report.with_suffix(".json").read_text())
                self.assertEqual(["lib/thread.cpp"], [w["file"] for w in data["macos-release"]], end)

    def test_macos_trace_reports_reused_build(self):
        api = GitLab([{"id": 6, "name": "test-macos", "status": "success"}],
                     {(6, "trace"): "this tree already passed in pipeline 123 (commit abc):\nnothing to do\n"})
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api)
        self.assertEqual(0, rc)
        self.assertEqual({}, json.loads(report.with_suffix(".json").read_text()))
        self.assertIn("already passed in pipeline 123", self.stdout.getvalue())

    def test_macos_trace_unreadable_success_is_a_failure(self):
        api = GitLab([{"id": 6, "name": "test-macos", "status": "success"}],
                     {(6, "trace"): "=== Building Qore on macOS ===\n"})
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(1, rc)

    def test_fetch_clean(self):
        api = GitLab([{"id": 1, "name": "build-ubuntu-amd64", "status": "success"}], {(1, "build/build.log"): "ok\n"})
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(0, rc)

    def test_fetch_with_the_read_token(self):
        api = GitLab([{"id": 1, "name": "build-ubuntu-amd64", "status": "success"}],
                     {(1, "build/build.log"): SAMPLE_LOG}, job_token_allowed=False)
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api, {"QORE_CI_READ_API_TOKEN": "rt"})
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        self.assertTrue(any(r[2] == "rt" for r in api.requests))

    def test_fetch_failure_is_a_failure(self):
        api = GitLab([], {}, job_token_allowed=False)
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(1, rc)

    def test_failed_build_without_log_is_reported_explicitly(self):
        jobs = [
            {"id": 1, "name": "build-ubuntu-amd64", "status": "success"},
            {"id": 3, "name": "build-alpine-amd64", "status": "failed"},
        ]
        api = GitLab(jobs, {(1, "build/build.log"): "[100%] Built target qore\n"})
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(0, rc)
        out = self.stdout.getvalue()
        self.assertIn("alpine-amd64-debug: no build.log in build-alpine-amd64 (job failed before producing the log)",
                      out)
        self.assertIn("missing build log(s) from failed build job(s): alpine-amd64-debug (build-alpine-amd64)", out)

    def test_both_macos_shards_contribute_warnings(self):
        src = "/var/tmp/builds/mirror/qore"
        trace = ("=== Building Qore on macOS ===\n"
                 f"-- Build files have been written to: {src}/build\n"
                 f"{src}/lib/QoreLib.cpp:17:4: warning: missing case [-Wswitch]\n"
                 "=== Running Tests ===\n")
        api = GitLab([{"id": 6, "name": "test-macos 1/2", "status": "success"},
                      {"id": 7, "name": "test-macos 2/2", "status": "failed"}],
                     {(6, "build/build.log"): CLANG_LOG, (7, "trace"): trace})
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api)
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        data = json.loads(report.with_suffix(".json").read_text())
        self.assertEqual(2, len(data["macos-release-1"]))
        self.assertEqual(["missing case"], [w["message"] for w in data["macos-release-2"]])

    def test_failed_macos_tests_still_reports_macos_warnings(self):
        api = GitLab([{"id": 6, "name": "test-macos", "status": "failed"}],
                     {(6, "build/build.log"): CLANG_LOG})
        self.addCleanup(api.close)
        rc, report = self.run_fetch(api)
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        data = json.loads(report.with_suffix(".json").read_text())
        self.assertEqual(["lib/QoreLib.cpp", "include/qore/intern/QoreLibIntern.h"],
                         [w["file"] for w in data["macos-release"]])

    def test_failed_macos_without_artifact_and_precompile_trace_in_summary(self):
        # Mutant M12: test-macos failed with no artifact and a trace ending before compile must appear in the
        # missing-failed-log summary
        api = GitLab([{"id": 6, "name": "test-macos", "status": "failed"}],
                     {(6, "trace"): "section_start:1:step_script\n=== Installing Rust toolchain ===\n"
                                    "curl: (22) error\nsection_end:2:step_script\n"
                                    "ERROR: Job failed: exit status 1\n"})
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(0, rc)
        out = self.stdout.getvalue()
        self.assertIn("job failed before the compiler log was available", out)
        self.assertIn("missing build log(s) from failed build job(s): macos-release (test-macos)", out)

    def test_failed_linux_build_with_log_still_reports_warnings(self):
        # A failed Linux build that produced build.log with warnings still reports them and exits WARNINGS_FOUND
        api = GitLab([{"id": 1, "name": "build-ubuntu-amd64", "status": "failed"}],
                     {(1, "build/build.log"): SAMPLE_LOG})
        self.addCleanup(api.close)
        rc, _ = self.run_fetch(api)
        self.assertEqual(cbw.WARNINGS_FOUND, rc)
        out = self.stdout.getvalue()
        self.assertIn("ubuntu-amd64-debug", out)
        self.assertIn("-Wattributes", out)
        self.assertIn("-Wformat-security", out)


class CiConfigTest(unittest.TestCase):
    def test_builds_keep_their_logs(self):
        # every script that builds Qore keeps its compiler output where the checker reads it
        for script, log in (("build.sh", "build.log"), ("test-macos.sh", '"${BUILD_DIR}/build.log"'),
                            ("build-separate-units.sh", '"${BUILD_DIR}/build.log"'), ("build-perf.sh", "build.log")):
            text = (ROOT / "test/docker_test" / script).read_text()
            self.assertIn(f"qore_ci_build_logged {log} ", text, script)

    def test_labels_name_the_build_type(self):
        # each log is labelled with the platform and the build type that the job's script configures, and the job's
        # artifacts keep it
        text = CI.read_text()
        for label, (job, log) in cbw.BUILD_JOBS.items():
            # the job's lines: indented or empty, up to the next top-level line
            m = re.search(rf"^{re.escape(job)}:\n(?P<body>(?:(?: .*)?\n)+)", text, re.M)
            self.assertTrue(m, f"{job} is a job of the pipeline")
            body = m.group("body")
            # the script that builds (tree-tested-skip.sh only ends a job whose tree has already passed)
            scripts = sorted(set(re.findall(r"test/docker_test/([\w-]+\.sh)", body)) - {"tree-tested-skip.sh"})
            self.assertEqual(1, len(scripts), f"{job} builds with one script: {scripts}")
            script = (ROOT / "test/docker_test" / scripts[0]).read_text()
            types = {t.lower() for t in re.findall(r"-DCMAKE_BUILD_TYPE=(?:\$\{CMAKE_BUILD_TYPE:-)?(\w+)", script)}
            self.assertEqual(1, len(types), f"{scripts[0]} configures one build type: {types}")
            build_type = types.pop()
            # a job that sets CMAKE_BUILD_TYPE makes that build, if its script takes it (build.sh); the others keep the
            # build type of their script
            job_type = re.search(r'^    CMAKE_BUILD_TYPE: "(\w+)"$', body, re.M)
            if job_type:
                self.assertIn("${CMAKE_BUILD_TYPE:-", script, f"{scripts[0]} takes the job's build type")
                build_type = job_type.group(1).lower()
            else:
                self.assertNotIn("CMAKE_BUILD_TYPE", body, f"{job} keeps the build type of its script")
            self.assertIn(build_type, ("debug", "release"))
            self.assertTrue(label.endswith(f"-{build_type}"), f"{label}: {job} makes a {build_type} build")
            paths = re.search(r"^\s+artifacts:\n(?:\s+when:.*\n)?\s+paths:\n(?P<paths>(?:\s+- .*\n)+)", body, re.M)
            self.assertTrue(paths, f"{job} keeps artifacts")
            kept = [p.strip()[2:].strip() for p in paths.group("paths").splitlines()]
            self.assertTrue(any(log == k or log.startswith(k.rstrip("/") + "/") for k in kept),
                            f"{job} keeps {log} in its artifacts: {kept}")

    def test_the_gcc_release_build_is_checked(self):
        # warnings that only the optimizations of a release build find (qore#7757) are reported from build-perf
        self.assertEqual(("build-perf", "build/build.log"), cbw.BUILD_JOBS["ubuntu-amd64-release"])

    def test_the_arm64_gcc_release_build_is_checked(self):
        # the aarch64 release build with gcc, whose frames build-alpine-arm64 checks (qore#8725)
        self.assertEqual(("build-alpine-arm64", "build/build.log"), cbw.BUILD_JOBS["alpine-arm64-release"])
        self.assertEqual(("build-alpine-arm64", "build/compile-memory.txt"), cbw.MEMORY_JOBS["alpine-arm64-release"])

    def test_parallel_compiler_output_is_grouped(self):
        make = shutil.which("gmake") or shutil.which("make")
        if not make or subprocess.run([make, "--output-sync=target", "--version"], capture_output=True).returncode:
            self.skipTest("checks GNU make 4 output grouping")
        with tempfile.TemporaryDirectory() as work:
            directory = Path(work)
            (directory / "Makefile").write_text(
                "all: first second\n"
                "first:\n\t@printf 'first diagnostic '; touch ready; "
                "while test ! -f done; do sleep 0.01; done; echo 'ends here'\n"
                "second:\n\t@while test ! -f ready; do sleep 0.01; done; "
                "echo 'second diagnostic'; touch done\n")
            subprocess.run(["sh", "-ec", '. "$1"; qore_ci_build_logged build.log "$2" -j2', "sh",
                            str(ROOT / "test/docker_test/ci-build-log.sh"), make], cwd=directory, check=True,
                           env={**os.environ, "MAKEFLAGS": "", "QORE_SRC_DIR": work},
                           capture_output=True, timeout=15)
            self.assertCountEqual(["first diagnostic ends here", "second diagnostic"],
                                  (directory / "build.log").read_text().splitlines()[1:])

    def test_logged_build_keeps_the_status(self):
        # the helper shows the output, keeps it with the source directory in its first line, and returns the
        # command's status
        with tempfile.TemporaryDirectory(prefix="qore-cbw-log-") as tmp:
            log = Path(tmp) / "build.log"
            for command, rc in (("echo compiling; exit 0", 0), ("echo failing; exit 7", 7)):
                result = subprocess.run(
                    ["sh", "-c", f'. "{ROOT}/test/docker_test/ci-build-log.sh"; '
                     f'qore_ci_build_logged "{log}" sh -c "{command}"; echo "rc=$?"'],
                    capture_output=True, text=True, env={**os.environ, "QORE_SRC_DIR": "/src/qore"})
                self.assertIn(f"rc={rc}", result.stdout)
                lines = log.read_text().splitlines()
                self.assertEqual("qore-ci-build-log source-dir=/src/qore", lines[0])
                self.assertIn(command.split(";")[0].split()[1], lines[1])

    def test_logged_build_status_under_errexit(self):
        # the build scripts that run with set -e and call the helper without a condition (test-macos.sh, build-perf.sh,
        # build-separate-units.sh; build.sh tests its status instead): it still returns the command's status, which
        # ends the script with it
        with tempfile.TemporaryDirectory(prefix="qore-cbw-log-") as tmp:
            log = Path(tmp) / "build.log"
            for shell in ("sh", "bash"):
                result = subprocess.run(
                    [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; '
                     f'qore_ci_build_logged "{log}" sh -c "echo failing; exit 7"; echo not-reached'],
                    capture_output=True, text=True, env={**os.environ, "QORE_SRC_DIR": "/src/qore"})
                self.assertEqual(7, result.returncode, f"{shell}: {result.stdout}{result.stderr}")
                self.assertIn("the build failed (exit code 7)", result.stdout, shell)
                self.assertNotIn("not-reached", result.stdout, shell)
                self.assertEqual("", result.stderr, shell)

    def test_logged_build_status_is_not_tee_s(self):
        # under set -e, with sh, bash and dash (no pipefail): the status of a logged build is the command's, and a tee
        # that fails (a stand-in that copies the output to stdout but writes nothing to the log file, as GNU tee does
        # when it cannot write the file: ENOSPC, EIO) does not end the script before the helper's message: a failed
        # build is reported with its own status, and a build that passed fails because its log is incomplete (the
        # warning check would read a log without its output); a build that ends without writing its status (its
        # group subshell killed) is reported as failed, not passed and not ended silently
        for shell in ("sh", "bash") + (("dash",) if shutil.which("dash") else ()):
            with tempfile.TemporaryDirectory(prefix="qore-cbw-log-") as tmp:
                log = Path(tmp) / "build.log"
                stub = Path(tmp) / "bin"
                stub.mkdir()
                status = Path(tmp) / "status"
                status.mkdir()
                env = {**os.environ, "QORE_SRC_DIR": "/src/qore", "TMPDIR": str(status)}
                # tee's own status, whatever it is (GNU tee exits 1; another tee, or a signal, gives another)
                for tee_rc, command, rc, message in (
                        (1, "echo failing; exit 7", 7, "the build failed (exit code 7): sh -c"),
                        (1, "echo compiling; exit 0", 1, "the build log is incomplete (tee exit 1): sh -c"),
                        (2, "echo failing; exit 7", 7, "the build failed (exit code 7): sh -c"),
                        (2, "echo compiling; exit 0", 2, "the build log is incomplete (tee exit 2): sh -c")):
                    (stub / "tee").write_text(f"#!/bin/sh\ncat\nexit {tee_rc}\n")
                    (stub / "tee").chmod(0o755)
                    result = subprocess.run(
                        [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; '
                         f'qore_ci_build_logged "{log}" sh -c "{command}"; echo reached'],
                        capture_output=True, text=True,
                        env={**env, "PATH": str(stub) + os.pathsep + os.environ.get("PATH", "")})
                    self.assertEqual(rc, result.returncode, f"{shell}: {result.stdout}{result.stderr}")
                    # the output is shown, the log has only its header, and the helper's message is the only one
                    self.assertIn(command.split(";")[0].split()[1], result.stdout, shell)
                    self.assertEqual(["qore-ci-build-log source-dir=/src/qore"], log.read_text().splitlines(), shell)
                    self.assertIn(message, result.stdout, shell)
                    self.assertEqual(1, sum(line.startswith("the build ") for line in result.stdout.splitlines()),
                                     shell)
                    self.assertNotIn("reached", result.stdout, shell)
                    self.assertEqual([], os.listdir(status), shell)
                # the log file cannot be written (its directory does not exist): called as a command of its own under
                # set -e (test-macos.sh, build-perf.sh, build-separate-units.sh), the header write ends the script and
                # the build does not run; with its status tested (build.sh's "|| build_rc=$?", in which set -e does
                # not apply), the build runs and the helper reports the incomplete log with tee's status.  No status
                # file is left behind in either case (it is made after the header)
                missing = Path(tmp) / "missing" / "build.log"
                result = subprocess.run(
                    [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; '
                     f'qore_ci_build_logged "{missing}" sh -c "echo compiling"; echo reached'],
                    capture_output=True, text=True, env=env)
                self.assertNotEqual(0, result.returncode, f"{shell}: {result.stdout}{result.stderr}")
                self.assertNotIn("reached", result.stdout, shell)
                self.assertNotIn("compiling", result.stdout, shell)
                self.assertIn(str(missing), result.stderr, shell)
                self.assertEqual([], os.listdir(status), shell)
                result = subprocess.run(
                    [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; build_rc=0; '
                     f'qore_ci_build_logged "{missing}" sh -c "echo compiling" || build_rc=$?; '
                     'echo "reached build_rc=$build_rc"'],
                    capture_output=True, text=True, env=env)
                self.assertEqual(0, result.returncode, f"{shell}: {result.stdout}{result.stderr}")
                self.assertIn("compiling", result.stdout, shell)
                self.assertRegex(result.stdout, r"the build log is incomplete \(tee exit ([1-9]\d*)\): sh -c echo "
                                 r"compiling\nreached build_rc=\1\n", shell)
                self.assertIn(str(missing), result.stderr, shell)
                self.assertEqual([], os.listdir(status), shell)
                # the same with a build that fails: its own status and message
                result = subprocess.run(
                    [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; build_rc=0; '
                     f'qore_ci_build_logged "{missing}" sh -c "echo failing; exit 7" || build_rc=$?; '
                     'echo "reached build_rc=$build_rc"'],
                    capture_output=True, text=True, env=env)
                self.assertEqual(0, result.returncode, f"{shell}: {result.stdout}{result.stderr}")
                self.assertIn("the build failed (exit code 7): sh -c echo failing; exit 7\nreached build_rc=7\n",
                              result.stdout, shell)
                self.assertNotIn("the build log is incomplete", result.stdout, shell)
                self.assertEqual([], os.listdir(status), shell)
                # the status is never written: the group subshell of the pipe (the command's parent) is killed, which
                # leaves the status file empty, or, after the command removed it, missing
                for command in ("echo started; kill -9 $PPID",
                                'echo started; ls \"$TMPDIR\"; rm -f \"$TMPDIR\"/qore-ci-build-status.*; '
                                'kill -9 $PPID'):
                    result = subprocess.run(
                        [shell, "-c", f'set -e; . "{ROOT}/test/docker_test/ci-build-log.sh"; '
                         f"qore_ci_build_logged \"{log}\" sh -c '{command}'; echo reached"],
                        capture_output=True, text=True, env=env)
                    self.assertEqual(255, result.returncode, f"{shell} {command}: {result.stdout}{result.stderr}")
                    self.assertIn("started", result.stdout, shell)
                    if "ls" in command:
                        # the status file is in TMPDIR
                        self.assertRegex(result.stdout, r"\nqore-ci-build-status\.\w{6}\n", shell)
                    self.assertIn("the build did not end normally (it wrote no exit status): sh -c", result.stdout,
                                  shell)
                    self.assertNotIn("reached", result.stdout, shell)
                    # the status file is removed (or was)
                    self.assertEqual([], os.listdir(status), f"{shell} {command}")

    def test_job_allows_only_the_warning_exit_code(self):
        text = CI.read_text()
        m = re.search(r"^check-build-warnings:\n(?P<body>(?:[ \n].*\n)+)", text, re.M)
        self.assertTrue(m, "the check-build-warnings job is defined")
        body = m.group("body")
        self.assertRegex(body, r"allow_failure:\s*\n\s+exit_codes:\s*\[3\]")
        self.assertIn("check-build-warnings.py --fetch", body)
        self.assertIn("tree-tested-skip.sh", body)
        for job, _ in cbw.BUILD_JOBS.values():
            self.assertRegex(body, rf"job: {job}\n\s+optional: true\n\s+artifacts: false")
        # the pipeline passes with the warning: pipeline-passed does not need the job
        passed = re.search(r"^pipeline-passed:\n(?P<body>(?:[ \n].*\n)+)", text, re.M).group("body")
        self.assertNotIn("check-build-warnings", passed)

    def test_job_runs_when_needed_job_fails_and_producers_keep_artifacts(self):
        # qore#9148: check-build-warnings must run with when: always so a failed needed job (e.g. test-macos)
        # does not skip the warnings report, and every producing job must upload its build log with when: always
        text = CI.read_text()
        body = re.search(r"^check-build-warnings:\n(?P<body>(?:[ \n].*\n)+)", text, re.M).group("body")
        self.assertNotIn("extends: .not-nightly", body)
        self.assertRegex(
            body,
            r"rules:\n\s+- if: \$CI_PIPELINE_SOURCE == \"merge_request_event\"\n\s+when: never\n"
            r"\s+- if: \$QORE_CI_NIGHTLY == \"security\"\n\s+when: never\n"
            r"\s+- if: \$QORE_CI_NIGHTLY == \"vendor-api\"\n\s+when: never\n"
            r"\s+- when: always\b",
        )
        for job, _ in cbw.BUILD_JOBS.values():
            job_body = re.search(rf"^{re.escape(job)}:\n(?P<body>(?:(?: .*)?\n)+)", text, re.M).group("body")
            self.assertRegex(job_body, r"(?m)^\s+artifacts:\n\s+when: always\b",
                             f"{job} must set artifacts: when: always so build logs are uploaded on failure")

    def test_build_scripts_delete_objects_on_failure_and_keep_logs(self):
        """SF1: both build.sh and build-perf.sh must delete *.o on failure so artifacts:when:always stays under the
        artifact size limit while preserving build.log (and compile-memory.txt for build.sh)."""
        import stat

        for script_name in ("build.sh", "build-perf.sh"):
            with self.subTest(script=script_name):
                script_src = (ROOT / "examples" / "test" / "docker_test" / script_name).read_text(encoding="utf-8")
                with tempfile.TemporaryDirectory() as td:
                    td_path = Path(td)
                    src_dir = td_path / "src"
                    docker_dir = src_dir / "test" / "docker_test"
                    bin_dir = td_path / "bin"
                    docker_dir.mkdir(parents=True)
                    bin_dir.mkdir(parents=True)

                    def write_exec(path, content):
                        path.write_text(content, encoding="utf-8")
                        path.chmod(path.stat().st_mode | stat.S_IXUSR)

                    script_path = docker_dir / script_name
                    write_exec(script_path, script_src)
                    write_exec(docker_dir / "github-auth.sh", "#!/bin/sh\n:\n")
                    write_exec(docker_dir / "print-ci-provenance.sh", "#!/bin/sh\nexit 0\n")
                    write_exec(docker_dir / "ci-build-deps.sh", "qore_ci_install_build_deps() { :; }\n")
                    write_exec(docker_dir / "ci-compiler.sh", "qore_ci_use_compiler() { :; }\n")
                    write_exec(docker_dir / "qmod-cache.sh",
                               "qore_qmod_cache_setup() { :; }\nqore_qmod_cache_finish() { :; }\n")
                    write_exec(docker_dir / "ci-build-log.sh",
                               'qore_ci_build_logged() { log="$1"; shift; "$@" > "$log" 2>&1; }\n')
                    write_exec(docker_dir / "ci-compile-memory.py",
                               'import sys\nif len(sys.argv) >= 4 and sys.argv[1] == "report":\n'
                               '    open(sys.argv[3], "w").write("peak: 1 MiB\\n")\n')
                    write_exec(docker_dir / "perf-build-targets.py", 'print("qore")\n')
                    write_exec(src_dir / "run_tests.sh", "#!/bin/sh\necho examples/test/perf.qtest\n")
                    write_exec(bin_dir / "pkg-config", "#!/bin/sh\nexit 0\n")
                    write_exec(bin_dir / "tree-sitter", "#!/bin/sh\nexit 0\n")
                    write_exec(bin_dir / "protoc", "#!/bin/sh\nexit 0\n")
                    write_exec(bin_dir / "qore", "#!/bin/sh\necho /usr/lib/qore-modules\n")
                    write_exec(bin_dir / "cmake", "#!/bin/sh\nexit 0\n")
                    # the scripts install missing build dependencies with the system's package manager: stub every one
                    # so the test never installs packages and does not depend on the host's image (Alpine has no Eigen3)
                    for tool in ("apt-get", "apk", "dnf", "yum", "cargo"):
                        write_exec(bin_dir / tool, "#!/bin/sh\nexit 0\n")
                    write_exec(bin_dir / "make",
                               "#!/bin/sh\nmkdir -p CMakeFiles/libqore.dir\n"
                               "echo obj > CMakeFiles/libqore.dir/foo.cpp.o\n"
                               "echo 'lib/Foo.cpp:1:1: warning: test [-Wtest]'\n"
                               "exit 2\n")

                    outside_dir = src_dir / "other"
                    outside_dir.mkdir(parents=True)
                    outside_obj = outside_dir / "keep.o"
                    outside_obj.write_text("keep\n", encoding="utf-8")

                    env = os.environ.copy()
                    env["PATH"] = str(bin_dir) + os.pathsep + env.get("PATH", "")
                    env["QORE_SRC_DIR"] = str(src_dir)
                    env["INSTALL_PREFIX"] = "/usr"
                    env["ENV_FILE"] = str(td_path / "nonexistent-env.sh")
                    res = subprocess.run(["sh", str(script_path)], env=env, capture_output=True, text=True)
                    self.assertNotEqual(0, res.returncode, f"{script_name} should fail when make fails")
                    obj_file = src_dir / "build" / "CMakeFiles" / "libqore.dir" / "foo.cpp.o"
                    build_log = src_dir / "build" / "build.log"
                    self.assertFalse(obj_file.exists(), f"{script_name} left *.o behind on failure")
                    self.assertTrue(outside_obj.exists(), f"{script_name} deleted *.o outside build/")
                    self.assertTrue(build_log.exists(), f"{script_name} lost build.log on failure")
                    self.assertIn("warning: test", build_log.read_text(encoding="utf-8"))
                    if script_name == "build.sh":
                        self.assertTrue((src_dir / "build" / "compile-memory.txt").exists(),
                                        "build.sh lost compile-memory.txt on failure")


if __name__ == "__main__":
    unittest.main()
