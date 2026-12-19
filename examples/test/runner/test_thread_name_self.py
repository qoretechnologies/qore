#!/usr/bin/env python3
"""The library and its modules name only the calling thread, never another one (qore#8593)

On Linux, glibc's ``pthread_setname_np()`` names the calling thread with ``prctl()``, but another thread by writing
``/proc/self/task/<tid>/comm``: it opens a descriptor for a moment, without close-on-exec.  That descriptor takes the
lowest free number, which can be a standard descriptor that the process has closed, at any time and in any thread:
it changes what the standard descriptors refer to while the library checks or reopens them, and a program that
another thread starts meanwhile inherits it as a standard stream.  A thread therefore names itself (the library's
``q_set_thread_name()``), and code that needs a new thread to have its name waits for it to name itself (as the
native thread reapers of ``lib/thread.cpp`` do).

A source fails this check when a call of ``pthread_setname_np()`` names a thread other than the calling one: its
first argument is not ``pthread_self()`` (the one-argument form of macOS names the calling thread).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]

#: the directories of the sources of the library and of its modules
SOURCE_DIRS = ("lib", "include", "modules")

#: the extensions of the sources checked
SUFFIXES = frozenset((".cpp", ".cc", ".c", ".h", ".hpp", ".qpp"))

#: a call of pthread_setname_np() and its arguments, up to the closing parenthesis of the call (no nested calls but
#: pthread_self())
CALL = re.compile(r"\bpthread_setname_np\s*\(((?:[^()]|\(\s*\))*)\)")


def strip_comments(text):
    """Returns the text without its C and C++ comments; string literals are kept"""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            # the newlines are kept, so that line numbers stay right
            out.append("\n" * text.count("\n", i, n if j < 0 else j))
            i = n if j < 0 else j + 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def other_thread_calls(text):
    """Returns (line, call) for each call in \\a text that names a thread other than the calling one"""
    code = strip_comments(text)
    rv = []
    for m in CALL.finditer(code):
        args = [a.strip() for a in m.group(1).split(",")]
        # the one-argument form (macOS) names the calling thread
        if len(args) == 1 or args[0] == "pthread_self()":
            continue
        rv.append((code.count("\n", 0, m.start()) + 1, m.group(0)))
    return rv


def sources():
    for d in SOURCE_DIRS:
        for p in sorted((ROOT / d).rglob("*")):
            if p.suffix in SUFFIXES and p.is_file() and "/build" not in str(p.relative_to(ROOT)):
                yield p


class ThreadNameSelfTest(unittest.TestCase):
    def test_sources_name_only_the_calling_thread(self):
        found = []
        checked = 0
        for p in sources():
            text = p.read_text(errors="replace")
            if "pthread_setname_np" not in text:
                continue
            checked += 1
            for line, call in other_thread_calls(text):
                found.append(f"{p.relative_to(ROOT)}:{line}: {call}")
        # the library names its threads (lib/thread.cpp): the check would pass without looking at anything if the
        # sources were not found
        self.assertGreater(checked, 0, "no source with a call of pthread_setname_np() was found")
        self.assertEqual([], found, "calls that name another thread (name the thread from itself instead)")

    def test_detects_another_thread(self):
        self.assertEqual([(2, 'pthread_setname_np(id, "x")')],
            other_thread_calls('int f() {\n    pthread_setname_np(id, "x");\n}\n'))

    def test_accepts_the_calling_thread(self):
        self.assertEqual([], other_thread_calls('pthread_setname_np(pthread_self(), "x");\n'
            'pthread_setname_np(pthread_self(), "x", nullptr);\npthread_setname_np("x");\n'))

    def test_ignores_comments(self):
        self.assertEqual([], other_thread_calls('// pthread_setname_np(id, "x");\n'
            '/* pthread_setname_np(id, "x"); */\n'))


if __name__ == "__main__":
    unittest.main()
