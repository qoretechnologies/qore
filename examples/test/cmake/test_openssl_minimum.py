#!/usr/bin/env python3
"""Verify the OpenSSL minimum of the Qore build (qore#8190) with CMAKE_EXECUTABLE (or cmake).

QUIC and HTTP/3 are always built and use only ngtcp2's ngtcp2_crypto_ossl backend, which needs the QUIC API of
OpenSSL 3.5, so OpenSSL 3.5 is the minimum: cmake/QoreCheckOpenSslVersion.cmake fails the configuration for an older
OpenSSL (or for a library that reports an older OpenSSL version, as LibreSSL and BoringSSL do) with a message that
names the version found, the minimum, the reason and OPENSSL_ROOT_DIR; CMakeLists.txt runs the check right after
finding OpenSSL; and the sources have no code paths or configuration checks left for older OpenSSL versions.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
SCRIPT = ROOT / "cmake" / "QoreCheckOpenSslVersion.cmake"

# configuration results and macros that only distinguished OpenSSL versions older than 3.5
REMOVED_MACROS = (
    "HAVE_OPENSSL_CONST", "HAVE_OPENSSL_HMAC_RV", "HAVE_OPENSSL_SHA512", "HAVE_OPENSSL_SHA", "HAVE_OPENSSL_MDC2",
    "NEED_SSL_CTX_NEW_CONST", "HAVE_X509_GET_SIGNATURE_NID", "HAVE_X509_GET0_SIGNATURE_CONST",
    "HAVE_X509_GET0_PUBKEY", "HAVE_OPENSSL_INIT_CRYPTO", "HAVE_SSL_SET_MAX_PROTO_VERSION", "HAVE_SSL_SET_HOSTFLAGS",
    "HAVE_SSL_SET1_HOST", "HAVE_EVP_MAC_CTX_NEW", "HAVE_SSL_READ_EX", "HAVE_BIO_METH_NEW", "HAVE_TLS_SERVER_METHOD",
    "HAVE_OPENSSL_ENGINE_H", "OPENSSL_3_PLUS", "OPENSSL_CONST", "OPENSSL_X509_GET0_SIGNATURE_CONST", "SSL_METHOD_CONST",
    "OPENSSL_VERSION_NUMBER", "OPENSSL_VERSION_MAJOR",
)


class OpenSslVersionCheckTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-openssl-minimum-")
        self.addCleanup(directory.cleanup)
        self.dir = Path(directory.name)

    def check(self, version, include_dir="/opt/fake-openssl/include"):
        """Runs qore_check_openssl_version() in script mode; returns the result and its output with the line
        breaks that CMake adds to wrapped messages removed"""
        driver = self.dir / "driver.cmake"
        driver.write_text(f'include("{SCRIPT.as_posix()}")\n'
                          'qore_check_openssl_version("${TEST_VERSION}" "${TEST_INCLUDE_DIR}")\n'
                          'message(STATUS "QORE-OPENSSL-CHECK-PASSED")\n')
        result = subprocess.run([CMAKE, f"-DTEST_VERSION={version}", f"-DTEST_INCLUDE_DIR={include_dir}", "-P",
                                 str(driver)], capture_output=True, text=True, timeout=60)
        return result, " ".join((result.stdout + result.stderr).split())

    def test_script_exists(self):
        self.assertTrue(SCRIPT.is_file(), f"{SCRIPT} is missing")

    def test_older_versions_are_rejected(self):
        # 2.0.0 is what LibreSSL reports (OPENSSL_VERSION_NUMBER 0x20000000L), 1.1.1 what BoringSSL reports
        for version in ("3.4.1", "3.4.0", "3.0.13", "3.0", "1.1.1w", "1.1.1", "2.0.0", "0.9.8zh"):
            with self.subTest(version=version):
                result, output = self.check(version)
                self.assertNotEqual(0, result.returncode, output)
                self.assertNotIn("QORE-OPENSSL-CHECK-PASSED", output)
                self.assertIn(f"OpenSSL {version} was found in /opt/fake-openssl/include", output)
                self.assertIn("requires OpenSSL 3.5 or later", output)
                self.assertIn("ngtcp2_crypto_ossl", output)
                self.assertIn("QUIC and HTTP/3", output)
                self.assertIn("LibreSSL, BoringSSL and quictls are not supported", output)
                self.assertIn("OPENSSL_ROOT_DIR", output)

    def test_unknown_version_is_rejected(self):
        result, output = self.check("")
        self.assertNotEqual(0, result.returncode, output)
        self.assertNotIn("QORE-OPENSSL-CHECK-PASSED", output)
        self.assertIn("the version of the OpenSSL found in /opt/fake-openssl/include could not be determined",
                      output)
        self.assertIn("requires OpenSSL 3.5 or later", output)
        self.assertIn("OPENSSL_ROOT_DIR", output)

    def test_supported_versions_are_accepted(self):
        for version in ("3.5.0", "3.5", "3.5.4", "3.6.0", "3.10.1", "4.0.0"):
            with self.subTest(version=version):
                result, output = self.check(version)
                self.assertEqual(0, result.returncode, output)
                self.assertIn("QORE-OPENSSL-CHECK-PASSED", output)
                self.assertNotIn("requires OpenSSL 3.5 or later", output)


class OpenSslMinimumSourceTest(unittest.TestCase):
    def test_configuration_runs_the_check_after_finding_openssl(self):
        source = (ROOT / "CMakeLists.txt").read_text()
        match = re.search(r'^find_package\(OpenSSL REQUIRED\)\n'
                          r'include\("\$\{CMAKE_SOURCE_DIR\}/cmake/QoreCheckOpenSslVersion\.cmake"\)\n'
                          r'qore_check_openssl_version\("\$\{OPENSSL_VERSION\}" "\$\{OPENSSL_INCLUDE_DIR\}"\)\n',
                          source, re.M)
        self.assertIsNotNone(match, "CMakeLists.txt does not check the OpenSSL version after finding OpenSSL")
        # there is only one place where Qore finds OpenSSL
        self.assertEqual(1, len(re.findall(r'find_package\s*\(\s*OpenSSL\b', source)))

    def test_no_checks_for_older_openssl_versions(self):
        pattern = re.compile(r"\b(" + "|".join(REMOVED_MACROS) + r")\b")
        paths = [ROOT / "cmake" / "unix-config.h.cmake", ROOT / "cmake" / "QoreMacrosIntern.cmake"]
        for directory in ("lib", "include"):
            for suffix in ("*.cpp", "*.h", "*.qpp", "*.c", "*.ypp", "*.lpp"):
                paths.extend((ROOT / directory).rglob(suffix))
        found = []
        for path in paths:
            for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
                if pattern.search(line):
                    found.append(f"{path.relative_to(ROOT)}:{number}: {line.strip()}")
        self.assertEqual([], found)


if __name__ == "__main__":
    unittest.main()
