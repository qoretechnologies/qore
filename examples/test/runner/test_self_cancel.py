#!/usr/bin/env python3
"""A test does not cancel its own thread with cancel_thread(gettid()).

Qore refuses such a call with THREAD-CANCEL-ERROR and leaves no cancellation behind, so code after it is not tested in
a cancelled thread.  Another thread has to cancel it, as cancelThisThread() in
examples/test/qlib/DataProvider/CatalogLockRelease.qtest does.  Only the test of the refusal itself makes the call.

Not found: a call with a TID that was stored in a variable first, and code in strings (child scripts, sources of a
Program).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_qunit_assert_results as qar


#: the test of the refusal
ALLOWED = {"examples/test/qore/threads/thread-cancel.qtest"}

SELF_CANCEL = re.compile(r"\bcancel_thread\s*\(\s*gettid\s*\(\s*\)")


def self_cancels(text):
    """The numbers of the lines whose code (not strings or comments) cancels the calling thread"""
    found = list(SELF_CANCEL.finditer(text))
    if not found:
        return []
    mask = qar.code_mask(text)
    return [text.count("\n", 0, m.start()) + 1 for m in found if mask[m.start()]]


class SelfCancelTest(unittest.TestCase):
    def test_sources(self):
        hits = []
        for path in qar.sources():
            name = path.relative_to(qar.ROOT).as_posix()
            if name not in ALLOWED:
                hits += [f"{name}:{line}" for line in self_cancels(path.read_text(errors="replace"))]
        self.assertEqual([], hits, "another thread has to cancel this one, see the text at the top of this file")

    def test_test_of_the_refusal(self):
        for name in ALLOWED:
            self.assertTrue(self_cancels((qar.ROOT / name).read_text()), f"{name} needs no exception any more")

    def test_forms(self):
        self.assertEqual([1], self_cancels("cancel_thread(gettid());"))
        self.assertEqual([2], self_cancels('\ncancel_thread( gettid (), "test");'))
        self.assertEqual([2], self_cancels("sub () {\n    cancel_thread(\n        gettid());\n}"))
        for text in ("cancel_thread(tid);", "# cancel_thread(gettid())", '"cancel_thread(gettid())"',
                     "/* cancel_thread(gettid()) */", "my_cancel_thread(gettid());", "cancel_thread(gettid_of(x));"):
            self.assertEqual([], self_cancels(text), text)


if __name__ == "__main__":
    unittest.main()
