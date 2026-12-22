#!/usr/bin/env python3
"""A host is checked for masking with its length, never as the C string of a string that holds it (qore#9640).

qore_msg_host_text() and qore_msg_host_masked() mask a host that can hold credentials, and a host with a NUL character
(a "socket=" host is percent-decoded, so "%00" gives one).  A std::string or a QoreString holds the whole host, but its
c_str() ends at the first NUL character: a check of that C string would see only the text before it, and a host that
holds credentials after a NUL would not be masked.  The C++ sources therefore pass the string itself, whose overloads
check all of its bytes; this test reports a call that passes the c_str(), data() or getBuffer() of a value.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

# a call of a host masking helper whose only argument is the C string of a value: its c_str(), data() or getBuffer()
# (ex: host.c_str(), h->c_str(), getHost()->c_str(), host.data(), str->getBuffer())
C_STR_CALL = re.compile(r"\bqore_msg_host_(?:text|masked)\s*\(\s*[^(),;]*(?:\([^()]*\))?[^(),;]*"
                        r"\b(?:c_str|data|getBuffer)\s*\(\s*\)\s*\)")


def source_files():
    for top in ("lib", "include", "modules"):
        base = ROOT / top
        if not base.is_dir():
            continue
        for path in base.rglob("*"):
            if path.suffix in (".cpp", ".h", ".qpp", ".cc", ".hpp") and path.is_file():
                # the vendored sources of the modules are not Qore's (ex: a tree-sitter grammar)
                if "third_party" in path.parts or "vendor" in path.parts:
                    continue
                yield path


def find_calls(text):
    return [text.count("\n", 0, m.start()) + 1 for m in C_STR_CALL.finditer(text)]


class MsgHostLengthTest(unittest.TestCase):
    def test_pattern(self):
        self.assertEqual(find_calls("x = qore_msg_host_text(host.c_str());"), [1])
        self.assertEqual(find_calls("if (qore_msg_host_masked(h->c_str())) {"), [1])
        self.assertEqual(find_calls("a;\nqore_msg_host_masked(u.getHost()->c_str())"), [2])
        self.assertEqual(find_calls("x = qore_msg_host_text( host . c_str ( ) );"), [1])
        self.assertEqual(find_calls("qore_msg_host_masked(host.data())"), [1])
        self.assertEqual(find_calls("qore_msg_host_text(str->getBuffer())"), [1])
        # the string itself, a length, and a c_str() of the result are right
        self.assertEqual(find_calls("x = qore_msg_host_text(host).c_str();"), [])
        self.assertEqual(find_calls("qore_msg_host_masked(host.c_str(), host.size())"), [])
        self.assertEqual(find_calls("qore_msg_host_masked(host.data(), host.size())"), [])
        self.assertEqual(find_calls("qore_msg_host_masked(*host)"), [])
        self.assertEqual(find_calls("qore_msg_host_text(name)"), [])

    def test_sources(self):
        found = []
        for path in source_files():
            text = path.read_text(encoding="utf-8", errors="replace")
            for line in find_calls(text):
                found.append("%s:%d" % (path.relative_to(ROOT), line))
        self.assertEqual(found, [], "a host masking helper is given the c_str() of a string; pass the string, so that "
                         "all of its bytes are checked (qore#9640)")
        # the scan found the helpers, so that a moved source tree cannot make it pass without checking anything
        self.assertGreater(sum(1 for p in source_files() if "qore_msg_host_" in p.read_text(encoding="utf-8",
                                                                                             errors="replace")), 10)


if __name__ == "__main__":
    unittest.main()
