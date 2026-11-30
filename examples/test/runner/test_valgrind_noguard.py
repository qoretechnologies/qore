#!/usr/bin/env python3
"""test/cpp/valgrind-noguard.c makes madvise(MADV_GUARD_INSTALL) fail with EINVAL and nothing else (qore#8062)

glibc 2.42 and later install the guard pages of thread stacks with madvise(MADV_GUARD_INSTALL), which valgrind (up to
at least 3.26.0) does not track, so memcheck can report invalid accesses in frame #0 of a function with a large frame
(https://bugs.kde.org/show_bug.cgi?id=514297).  The wrapper runs a command with that call refused, so that glibc falls
back to mprotect(PROT_NONE) guard pages; see "Running Tests Under valgrind" in CLAUDE.md.  These tests build the
wrapper and a probe, and check that the command that the wrapper runs gets EINVAL for MADV_GUARD_INSTALL, while other
madvise() advice and other system calls work, and that the wrapper passes the command's exit status on.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import errno
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "test" / "cpp" / "valgrind-noguard.c"

#: a probe that reports the result of MADV_GUARD_INSTALL and of MADV_DONTNEED on a mapping of its own
PROBE = r"""
#include <errno.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MADV_GUARD_INSTALL
#define MADV_GUARD_INSTALL 102
#endif

int main(void) {
    long page = sysconf(_SC_PAGESIZE);
    void* p = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        perror("mmap");
        return 3;
    }
    int guard = madvise(p, page, MADV_GUARD_INSTALL);
    int guard_errno = guard ? errno : 0;
    int dontneed = madvise((char*)p + page, page, MADV_DONTNEED);
    int dontneed_errno = dontneed ? errno : 0;
    printf("guard=%d errno=%d dontneed=%d errno=%d\n", guard, guard_errno, dontneed, dontneed_errno);
    return 0;
}
"""

SUPPORTED = sys.platform.startswith("linux") and platform.machine() in ("x86_64", "aarch64")


def compiler():
    for cc in ("cc", "gcc", "clang"):
        path = shutil.which(cc)
        if path:
            return path
    return None


@unittest.skipUnless(SUPPORTED, "the wrapper is for Linux on x86_64 and aarch64")
@unittest.skipUnless(compiler(), "no C compiler")
class ValgrindNoguardTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="noguard-")
        tmp = Path(cls.tmp.name)
        cls.wrapper = tmp / "valgrind-noguard"
        cls.probe = tmp / "probe"
        probe_src = tmp / "probe.c"
        probe_src.write_text(PROBE)
        cc = compiler()
        for src, out in ((SOURCE, cls.wrapper), (probe_src, cls.probe)):
            r = subprocess.run([cc, "-O2", "-Wall", "-Werror", "-o", str(out), str(src)], capture_output=True,
                               text=True)
            if r.returncode:
                cls.tmp.cleanup()
                raise AssertionError("cannot build %s: %s" % (src.name, r.stderr))

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_probe(self, wrapped):
        cmd = [str(self.wrapper), str(self.probe)] if wrapped else [str(self.probe)]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        self.assertEqual(0, r.returncode, r.stderr)
        fields = dict(f.split("=") for f in r.stdout.split()[:2])
        rest = r.stdout.split()[2:4]
        return int(fields["guard"]), int(fields["errno"]), int(rest[0].split("=")[1]), int(rest[1].split("=")[1])

    def test_guard_install_fails_with_einval(self):
        guard, guard_errno, _, _ = self.run_probe(True)
        self.assertEqual(-1, guard)
        self.assertEqual(errno.EINVAL, guard_errno)

    def test_other_advice_works(self):
        _, _, dontneed, dontneed_errno = self.run_probe(True)
        self.assertEqual((0, 0), (dontneed, dontneed_errno))

    def test_unwrapped_probe_is_not_refused_by_the_filter(self):
        # without the wrapper the kernel decides: 0 where it supports MADV_GUARD_INSTALL (Linux 6.13+), EINVAL where
        # it does not; MADV_DONTNEED always works, which shows that the probe itself is sound
        guard, guard_errno, dontneed, _ = self.run_probe(False)
        self.assertIn((guard, guard_errno), ((0, 0), (-1, errno.EINVAL)))
        self.assertEqual(0, dontneed)

    def test_exit_status_is_passed_on(self):
        r = subprocess.run([str(self.wrapper), "sh", "-c", "exit 7"], capture_output=True, text=True, timeout=60)
        self.assertEqual(7, r.returncode, r.stderr)

    def test_missing_command(self):
        r = subprocess.run([str(self.wrapper), str(Path(self.tmp.name) / "does-not-exist")], capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(127, r.returncode)
        self.assertIn("execvp", r.stderr)

    def test_usage(self):
        r = subprocess.run([str(self.wrapper)], capture_output=True, text=True, timeout=60)
        self.assertEqual(2, r.returncode)
        self.assertIn("usage: valgrind-noguard", r.stderr)


if __name__ == "__main__":
    unittest.main()
