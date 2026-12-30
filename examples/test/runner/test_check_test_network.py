#!/usr/bin/env python3
"""Tests for tools/check-test-network.py (-j, --seccomp-bpf, --ci, exceptions, stale checks)."""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools" / "check-test-network.py"
REPO_EXCEPTIONS = ROOT / "tools" / "check-test-network-exceptions.txt"


def load_tool():
    spec = importlib.util.spec_from_file_location("check_test_network", TOOL)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def find_qore_build() -> Path | None:
    """Locate a Qore build directory with an executable qore binary."""
    candidates = []
    if os.environ.get("QORE_BUILD_DIR"):
        candidates.append(Path(os.environ["QORE_BUILD_DIR"]))
    if os.environ.get("QORE_BINARY"):
        candidates.append(Path(os.environ["QORE_BINARY"]).resolve().parent)
    candidates.extend([ROOT / "build-debug", ROOT / "build"])
    for cand in candidates:
        if cand and os.access(cand / "qore", os.X_OK):
            return cand.resolve()
    return None


class CheckTestNetworkUnitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ctn = load_tool()

    def test_is_doc_ip(self):
        for addr in ("192.0.2.1", "192.0.2.254", "198.51.100.42", "203.0.113.9", "2001:db8::1", "::ffff:192.0.2.7"):
            self.assertTrue(self.ctn.is_doc_ip(addr), f"expected doc IP: {addr}")
        for addr in ("93.184.216.34", "8.8.8.8", "1.1.1.1", "127.0.0.1", "::1", "2606:2800:220:1::1"):
            self.assertFalse(self.ctn.is_doc_ip(addr), f"expected non-doc IP: {addr}")

    def test_is_invalid_domain(self):
        for name in ("invalid", "probe.invalid", "probe.example.invalid", "A.B.INVALID."):
            self.assertTrue(self.ctn.is_invalid_domain(name), f"expected .invalid: {name}")
        for name in ("example.com", "nonexistent.invalid.host", "localhost", "myinvalid"):
            self.assertFalse(self.ctn.is_invalid_domain(name), f"expected non-.invalid: {name}")

    def test_match_exception(self):
        self.assertTrue(self.ctn.match_exception("lookup", "api.example.org", "api.example.org"))
        self.assertTrue(self.ctn.match_exception("lookup", "API.EXAMPLE.ORG.", "api.example.org"))
        self.assertTrue(self.ctn.match_exception("lookup", "sub.example.org", "*.example.org"))
        self.assertFalse(self.ctn.match_exception("lookup", "example.org", "*.example.org"))
        self.assertTrue(self.ctn.match_exception("connect", "198.51.100.5", "198.51.100.0/24"))
        self.assertTrue(self.ctn.match_exception("connect", "198.51.100.5", "198.51.100.5"))
        self.assertFalse(self.ctn.match_exception("connect", "198.51.100.6", "198.51.100.5"))

    def test_repo_exceptions_file_is_valid(self):
        by_path, errors = self.ctn.load_exceptions(REPO_EXCEPTIONS, ROOT)
        self.assertEqual([], errors, f"invalid repo exceptions file: {errors}")
        self.assertGreater(len(by_path), 0)
        for entries in by_path.values():
            for entry in entries:
                self.assertTrue(entry.reason)
                self.assertFalse(self.ctn.is_invalid_domain(entry.pattern),
                                 f"*.invalid does not belong in exceptions: {entry}")
                if entry.kind == "connect":
                    self.assertFalse(self.ctn.is_doc_ip(entry.pattern.split("/")[0]),
                                     f"RFC 5737/3849 IP does not belong in exceptions: {entry}")

    def test_load_exceptions_rejects_missing_file_and_malformed_lines(self):
        with tempfile.TemporaryDirectory(prefix="qnet-exc-") as td:
            exc_file = Path(td) / "exc.txt"
            exc_file.write_text(
                "# comment\n"
                "examples/test/nonexistent-file-99999.qtest\tlookup\texample.com\tstale file\n"
                "examples/test/qore/functions/gethost.qtest\tlookup\texample.com\t\n"
                "examples/test/qore/functions/gethost.qtest\tbadkind\texample.com\tbad kind\n"
                "examples/test/qore/functions/gethost.qtest\tconnect\tnot-an-ip\tbad ip\n"
                "bad-line-without-tabs\n",
                encoding="utf-8",
            )
            by_path, errors = self.ctn.load_exceptions(exc_file, ROOT)
            self.assertEqual({}, by_path)
            self.assertEqual(5, len(errors), f"expected 5 validation errors, got: {errors}")
            self.assertTrue(any("file not found" in e for e in errors))
            self.assertTrue(any("non-empty" in e for e in errors))
            self.assertTrue(any("invalid kind" in e for e in errors))
            self.assertTrue(any("invalid IP/CIDR" in e for e in errors))
            self.assertTrue(any("4 tab-separated columns" in e for e in errors))


class CheckTestNetworkLiveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = find_qore_build()
        if cls.build is None:
            raise unittest.SkipTest("no built Qore binary available (set QORE_BUILD_DIR or build in build-debug/)")
        cls.td = tempfile.TemporaryDirectory(prefix="qnet-tool-test-")
        cls.tmp = Path(cls.td.name)

        cls.q_clean = cls._write_qtest("clean.qtest", """
            assertEq("127.0.0.1", gethostbyname("127.0.0.1"));
        """)
        cls.q_public_dns = cls._write_qtest("public_dns.qtest", """
            gethostbyname("public-probe.qore-test.com");
            assertEq("127.0.0.1", gethostbyname("127.0.0.1"));
        """)
        cls.q_public_ip = cls._write_qtest("public_ip.qtest", """
            Socket s();
            try {
                s.connect("93.184.216.34:80", 100);
            } catch () {
            }
            assertEq("127.0.0.1", gethostbyname("127.0.0.1"));
        """)
        cls.q_doc_ip = cls._write_qtest("doc_ip.qtest", """
            Socket s();
            try {
                s.connect("192.0.2.1:80", 100);
            } catch () {
            }
            try {
                s.connect("[2001:db8::1]:80", 100);
            } catch () {
            }
            assertEq("127.0.0.1", gethostbyname("127.0.0.1"));
        """)
        cls.q_invalid_dns = cls._write_qtest("invalid_dns.qtest", """
            gethostbyname("probe.example.invalid");
            assertEq("127.0.0.1", gethostbyname("127.0.0.1"));
        """)
        cls.empty_exc = cls.tmp / "empty-exc.txt"
        cls.empty_exc.write_text("# empty\n", encoding="utf-8")

        # Probe namespace availability once
        probe = cls._run(cls.q_clean)
        if probe.returncode == 2:
            cls.td.cleanup()
            raise unittest.SkipTest(f"check-test-network.py cannot run in this environment: {probe.stderr.strip()}")

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "td"):
            cls.td.cleanup()

    @classmethod
    def _write_qtest(cls, name: str, body: str) -> Path:
        path = cls.tmp / name
        path.write_text(
            "#!/usr/bin/env qore\n"
            "%modern\n"
            f'%prepend-module-path "{ROOT / "qlib"}"\n'
            "%requires QUnit\n"
            "%exec-class ProbeTest\n"
            "class ProbeTest inherits QUnit::Test {\n"
            '    constructor() : Test("ProbeTest", "1.0") {\n'
            '        addTestCase("probe", \\probe());\n'
            "        set_return_value(main());\n"
            "    }\n"
            "    probe() {\n"
            f"{body}\n"
            "    }\n"
            "}\n",
            encoding="utf-8",
        )
        return path

    @classmethod
    def _run(cls, *extra_args) -> subprocess.CompletedProcess:
        cmd = [sys.executable, str(TOOL), "--build", str(cls.build), *[str(a) for a in extra_args]]
        return subprocess.run(cmd, capture_output=True, text=True, cwd=str(ROOT))

    def test_public_dns_fails_strict_and_ci_without_leaking_target(self):
        r_strict = self._run(self.q_public_dns)
        self.assertEqual(1, r_strict.returncode, r_strict.stdout + r_strict.stderr)
        self.assertIn("lookup ", r_strict.stdout)
        self.assertNotIn("public-probe.qore-test.com", r_strict.stdout)

        r_ci = self._run("--ci", "--exceptions", self.empty_exc, self.q_public_dns)
        self.assertEqual(1, r_ci.returncode, r_ci.stdout + r_ci.stderr)
        self.assertIn("lookup ", r_ci.stdout)
        self.assertNotIn("public-probe.qore-test.com", r_ci.stdout)

    def test_public_ip_fails_strict_and_ci_without_leaking_target(self):
        r_strict = self._run(self.q_public_ip)
        self.assertEqual(1, r_strict.returncode, r_strict.stdout + r_strict.stderr)
        self.assertIn("connect ", r_strict.stdout)
        self.assertNotIn("93.184.216.34", r_strict.stdout)

        r_ci = self._run("--ci", "--exceptions", self.empty_exc, self.q_public_ip)
        self.assertEqual(1, r_ci.returncode, r_ci.stdout + r_ci.stderr)
        self.assertIn("connect ", r_ci.stdout)
        self.assertNotIn("93.184.216.34", r_ci.stdout)

    def test_doc_ip_fails_strict_and_passes_ci(self):
        r_strict = self._run(self.q_doc_ip)
        self.assertEqual(1, r_strict.returncode, r_strict.stdout + r_strict.stderr)
        self.assertIn("connect ", r_strict.stdout)

        r_ci = self._run("--ci", "--exceptions", self.empty_exc, self.q_doc_ip)
        self.assertEqual(0, r_ci.returncode, r_ci.stdout + r_ci.stderr)

    def test_invalid_domain_fails_strict_and_passes_ci(self):
        r_strict = self._run(self.q_invalid_dns)
        self.assertEqual(1, r_strict.returncode, r_strict.stdout + r_strict.stderr)
        self.assertIn("lookup ", r_strict.stdout)

        r_ci = self._run("--ci", "--exceptions", self.empty_exc, self.q_invalid_dns)
        self.assertEqual(0, r_ci.returncode, r_ci.stdout + r_ci.stderr)

    def test_exception_passes_when_observed_and_fails_when_stale(self):
        exc_ok = self.tmp / "exc-ok.txt"
        exc_ok.write_text(
            f"{self.q_public_dns}\tlookup\tpublic-probe.qore-test.com\ttest exception match\n",
            encoding="utf-8",
        )
        r_ok = self._run("--ci", "--exceptions", exc_ok, self.q_public_dns)
        self.assertEqual(0, r_ok.returncode, r_ok.stdout + r_ok.stderr)

        exc_stale = self.tmp / "exc-stale.txt"
        exc_stale.write_text(
            f"{self.q_clean}\tlookup\tpublic-probe.qore-test.com\tstale entry that clean test never triggers\n",
            encoding="utf-8",
        )
        r_stale = self._run("--ci", "--exceptions", exc_stale, self.q_clean)
        self.assertEqual(1, r_stale.returncode, r_stale.stdout + r_stale.stderr)
        self.assertIn("stale-exception lookup public-probe.qore-test.com", r_stale.stdout)

    def test_parallel_jobs_and_seccomp_bpf(self):
        r_par = self._run("-j", "2", "--seccomp-bpf", "--ci", "--exceptions", self.empty_exc,
                          self.q_clean, self.q_doc_ip, self.q_invalid_dns)
        self.assertEqual(0, r_par.returncode, r_par.stdout + r_par.stderr)

        r_seccomp_fail = self._run("--seccomp-bpf", "--ci", "--exceptions", self.empty_exc, self.q_public_ip)
        self.assertEqual(1, r_seccomp_fail.returncode, r_seccomp_fail.stdout + r_seccomp_fail.stderr)
        self.assertIn("connect ", r_seccomp_fail.stdout)


if __name__ == "__main__":
    unittest.main()
