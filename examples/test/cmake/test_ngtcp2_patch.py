#!/usr/bin/env python3
"""Verify cmake/PatchNgtcp2OpenSslForkNotices.cmake with CMAKE_EXECUTABLE (or cmake): the ngtcp2 warnings about the
quictls and LibreSSL backends, which the Qore build never has, become status messages, the warning about the ossl
backend that Qore uses stays, the patch is idempotent, and sources without the messages fail.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
SCRIPT = ROOT / "cmake" / "PatchNgtcp2OpenSslForkNotices.cmake"

# the backend messages of ngtcp2 1.25.0's crypto/CMakeLists.txt
CRYPTO = '''if(HAVE_QUICTLS)
  add_subdirectory(quictls)
elseif(ENABLE_OPENSSL)
  message(WARNING "libngtcp2_crypto_quictls library is disabled due to lack of good quictls")
endif()

if(HAVE_LIBRESSL)
  add_subdirectory(quictls)
elseif(ENABLE_OPENSSL)
  message(WARNING "libngtcp2_crypto_libressl library is disabled due to lack of good LibreSSL")
endif()

if(HAVE_OSSL)
  add_subdirectory(ossl)
elseif(ENABLE_OPENSSL)
  message(WARNING "libngtcp2_crypto_ossl library is disabled due to lack of good ossl")
endif()
'''


class Ngtcp2PatchTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-ngtcp2-patch-")
        self.addCleanup(directory.cleanup)
        self.source = Path(directory.name)
        (self.source / "crypto").mkdir()
        self.crypto = self.source / "crypto" / "CMakeLists.txt"

    def patch(self):
        return subprocess.run([CMAKE, "-P", str(SCRIPT)], cwd=self.source, capture_output=True, text=True,
                              timeout=60)

    def test_fork_warnings_become_status_messages(self):
        self.crypto.write_text(CRYPTO)
        result = self.patch()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        patched = self.crypto.read_text()
        expected = CRYPTO.replace('message(WARNING "libngtcp2_crypto_quictls',
                                  'message(STATUS "libngtcp2_crypto_quictls').replace(
            'message(WARNING "libngtcp2_crypto_libressl', 'message(STATUS "libngtcp2_crypto_libressl')
        self.assertEqual(expected, patched)
        self.assertIn('message(WARNING "libngtcp2_crypto_ossl library is disabled', patched)

        # patching again changes nothing and keeps the modification time
        os.utime(self.crypto, ns=(1_000_000_000, 1_000_000_000))
        result = self.patch()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual(expected, self.crypto.read_text())
        self.assertEqual(1_000_000_000, self.crypto.stat().st_mtime_ns)

    def test_changed_sources_fail(self):
        self.crypto.write_text(CRYPTO.replace("lack of good quictls", "lack of a QUIC-capable quictls"))
        result = self.patch()
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        # CMake wraps the error message
        self.assertIn("update cmake/PatchNgtcp2OpenSslForkNotices.cmake",
                      " ".join((result.stdout + result.stderr).split()))
        self.crypto.unlink()
        result = self.patch()
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
