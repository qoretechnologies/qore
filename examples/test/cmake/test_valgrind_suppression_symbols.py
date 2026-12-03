"""Keep the libqore function names in the Linux Valgrind suppressions in sync with a debug build."""

import fnmatch
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest


ROOT = Path(__file__).resolve().parents[3]
SUPPRESSIONS = ROOT / "examples/test/valgrind.supp"
# The library frames in this file belong to LLVM. Match its namespace, not mentions of LLVM in
# argument types: optimizeModule takes an llvm::Module but is a file-local function in libqore.
LLVM_FUNCTION = re.compile(r"^_ZN[rVKRO]*4llvm")


def qore_frames(source):
    entry = None
    for raw_line in source.splitlines():
        line = raw_line.partition("#")[0].strip()
        if not line:
            continue
        if line == "{":
            entry = ""
        elif line == "}":
            entry = None
        elif entry == "":
            entry = line
        elif entry and line.startswith("fun:"):
            frame = line[4:]
            if not LLVM_FUNCTION.match(frame):
                yield entry, frame


def stale_frames(source, library):
    frames = list(qore_frames(source))
    missing = {frame for _, frame in frames}
    # Valgrind accepts * and ? in a frame pattern. Literal brackets are common in C++ names.
    patterns = {frame: re.compile(fnmatch.translate(frame.replace("[", "[[]")))
                for frame in missing if "*" in frame or "?" in frame}
    with subprocess.Popen(["nm", "-P", "-p", "--defined-only", str(library)],
                          stdout=subprocess.PIPE, text=True, errors="replace") as nm:
        for line in nm.stdout:
            fields = line.split(None, 2)
            if len(fields) >= 2 and fields[1] in {"t", "T", "W", "i", "I"}:
                symbol = fields[0]
                missing.discard(symbol)
                for pattern in list(patterns):
                    if patterns[pattern].fullmatch(symbol):
                        missing.discard(pattern)
                        del patterns[pattern]
        if nm.wait():
            raise RuntimeError(f"nm failed to read {library}")
    return [f"{entry}: fun:{frame}" for entry, frame in frames if frame in missing]


@unittest.skipUnless(sys.platform.startswith("linux"), "suppressions name Linux ELF frames")
class ValgrindSuppressionSymbolsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = Path(os.environ.get("QORE_TEST_BUILD_DIR", ROOT / "build"))
        cls.library = build / "libqore.so"
        if not cls.library.exists() and "QORE_TEST_BUILD_DIR" not in os.environ:
            raise unittest.SkipTest("set QORE_TEST_BUILD_DIR to the Qore debug build")

    def test_stale_frame_names_its_entry(self):
        # Include a real libqore frame and a foreign frame in the same entry.
        _, valid = next(qore_frames(SUPPRESSIONS.read_text()))
        source = f"""{{
            negative-fixture
            Memcheck:Cond
            fun:_ZN4llvm11PassBuilder7exampleEv
            fun:{valid}
            fun:qore_deliberately_stale_frame
        }}"""
        self.assertEqual(stale_frames(source, self.library),
                         ["negative-fixture: fun:qore_deliberately_stale_frame"])

    def test_checked_in_frames(self):
        stale = stale_frames(SUPPRESSIONS.read_text(), self.library)
        self.assertFalse(stale, "\n" + "\n".join(stale))


if __name__ == "__main__":
    unittest.main()
