#!/usr/bin/env python3
"""Verify cmake/PatchCaresCloexec.cmake with CMAKE_EXECUTABLE (or cmake): every fopen() in the bundled c-ares library
(ares_buf_load_file() and ares_init_rand_engine()) is patched to open with O_CLOEXEC on POSIX, the patch is idempotent,
and changed or missing sources fail loudly (qore#9120).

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
SCRIPT = ROOT / "cmake" / "PatchCaresCloexec.cmake"

ARES_BUF_C = '''#include "ares_private.h"
#include "ares_buf.h"
#include <limits.h>

ares_status_t ares_buf_load_file(const char *filename, ares_buf_t *buf)
{
  FILE *fp = NULL;
  fp = fopen(filename, "rb");
  return fp ? ARES_SUCCESS : ARES_EFILE;
}
'''

ARES_RAND_C = '''#include "ares_private.h"
#include <stdlib.h>

static ares_bool_t ares_init_rand_engine(ares_rand_state *state)
{
#if defined(CARES_RANDOM_FILE)
  if (!(state->bad_backends & ARES_RAND_FILE)) {
    state->type            = ARES_RAND_FILE;
    state->state.rand_file = fopen(CARES_RANDOM_FILE, "rb");
    if (state->state.rand_file) {
      return ARES_TRUE;
    }
  }
#endif
  return ARES_TRUE;
}
'''


class CaresPatchTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-cares-patch-")
        self.addCleanup(directory.cleanup)
        self.source = Path(directory.name)
        (self.source / "src" / "lib" / "str").mkdir(parents=True)
        (self.source / "src" / "lib" / "util").mkdir(parents=True)
        self.buf_c = self.source / "src" / "lib" / "str" / "ares_buf.c"
        self.rand_c = self.source / "src" / "lib" / "util" / "ares_rand.c"

    def patch(self):
        return subprocess.run([CMAKE, "-P", str(SCRIPT)], cwd=self.source, capture_output=True, text=True,
                              timeout=60)

    def test_both_files_patched_and_idempotent(self):
        self.buf_c.write_text(ARES_BUF_C)
        self.rand_c.write_text(ARES_RAND_C)
        result = self.patch()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

        buf_patched = self.buf_c.read_text()
        rand_patched = self.rand_c.read_text()
        self.assertIn("open(filename, O_RDONLY | O_CLOEXEC)", buf_patched)
        self.assertIn("fdopen(fd, \"rb\")", buf_patched)
        self.assertIn("open(CARES_RANDOM_FILE, O_RDONLY | O_CLOEXEC)", rand_patched)
        self.assertIn("fdopen(fd, \"rb\")", rand_patched)

        # Idempotent: patching again changes nothing and preserves mtime
        os.utime(self.buf_c, ns=(1_000_000_000, 1_000_000_000))
        os.utime(self.rand_c, ns=(1_000_000_000, 1_000_000_000))
        result = self.patch()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual(buf_patched, self.buf_c.read_text())
        self.assertEqual(rand_patched, self.rand_c.read_text())
        self.assertEqual(1_000_000_000, self.buf_c.stat().st_mtime_ns)
        self.assertEqual(1_000_000_000, self.rand_c.stat().st_mtime_ns)

    def test_changed_or_missing_sources_fail(self):
        self.buf_c.write_text(ARES_BUF_C.replace('fopen(filename, "rb")', 'fopen(filename, "r")'))
        self.rand_c.write_text(ARES_RAND_C)
        result = self.patch()
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("update cmake/PatchCaresCloexec.cmake",
                      " ".join((result.stdout + result.stderr).split()))

        self.buf_c.write_text(ARES_BUF_C)
        self.rand_c.write_text(ARES_RAND_C.replace('fopen(CARES_RANDOM_FILE, "rb")', 'fopen(CARES_RANDOM_FILE, "r")'))
        result = self.patch()
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("update cmake/PatchCaresCloexec.cmake",
                      " ".join((result.stdout + result.stderr).split()))

        self.rand_c.unlink()
        result = self.patch()
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
