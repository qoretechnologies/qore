#!/usr/bin/env python3
"""Every refusal of an access by a sandbox is raised with qore_raise_access_refusal().

The host reads how many accesses to files, addresses, processes and datasources were refused with
SandboxManager::getAccessRefusals().  A refusal is counted because the C++ code raises it with
qore_raise_access_refusal(), never because of the text of its code, which a program can choose for its own exceptions
(qore#10461).  A refusal raised with ExceptionSink::raiseException() would not be counted, so the codes of refusals are
in the C++ sources only where LITERALS allows them, and each call that raises an exception with a code that is not a
literal is in access-refusal-codes.txt with its reason.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).with_name("access-refusal-codes.txt")

HEADER = """# The calls that raise an exception with a code that is not a literal, once for each file and expression:
# <file> | <expression> | <why no refusal of an access is raised there without being counted>
# Checked by test_access_refusals.py (qore#10461).
"""

CODE = re.compile(r"\b(?:FILESYSTEM|NETWORK|PROCESS|DATASOURCE)-ACCESS-DENIED\b")

# the lines that may name the code of a refusal, with the reason
LITERALS = {
    "lib/thread.cpp": [
        (r'^return "[A-Z]+-ACCESS-DENIED";$', "the codes of qore_raise_access_refusal()"),
    ],
    "lib/Datasource.cpp": [
        (r"strcmp\(err_str, ", "gives the refusal of a policy, counted there, a text for restricted code"),
    ],
    "lib/QC_SandboxManager.qpp": [
        (r'^if \(q_check_host_service\(\*h, nullptr, "NETWORK-ACCESS-DENIED", xsink\)\) \{$',
            "counted with qore_count_access_refusal() in the next line"),
        (r"strcmp\(err_str\.c_str\(\), ", "reads the answer of a question, which is not counted"),
    ],
    "lib/QoreFile.cpp": [
        (r"strcmp\(\w+\.c_str\(\), ", "compares the answer of a check with a sink of its own"),
        (r"^QoreString code\(", "the code of such an answer; a refusal is raised with qore_raise_access_refusal()"),
    ],
    "lib/QoreTimeZoneManager.cpp": [
        (r"^QoreString code\(", "the code of the answer of a check with a sink of its own"),
        (r'^raisePathDenied\(name, "FILESYSTEM-ACCESS-DENIED", xsink\);$', "raises it as a refusal"),
        (r"^if \(!strcmp\(code, ", "raisePathDenied(): the code of a refusal goes to qore_raise_access_refusal()"),
    ],
    "modules/krb5/src/krb5-module.cpp": [
        (r"^std::string code = err_str->empty\(\) \? ", "the code of the answer of a check with a sink of its own"),
    ],
    "modules/mongodb/src/QoreMongoStream.cpp": [
        (r"\? std::string\(access_err\.c_str\(\), access_err\.size\(\)\) : ",
            "the code of a refusal of the policy, which was counted, kept for the caller"),
        (r'^"MongoDB connection denied by sandbox: NETWORK-ACCESS-DENIED: ',
            "the text of an error of the driver, counted with qore_count_access_refusal() before it"),
    ],
}

RAISE = re.compile(r"\braise(?:Errno)?Exception(?:Arg)?\s*\(")


def without_comments(text):
    """the text with its comments blanked, strings kept, and the same lines"""
    def blank(m):
        return m.group() if m.group()[0] in "\"'" else re.sub(r"[^\n]", " ", m.group())
    return re.sub(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', blank, text, flags=re.S)


def sources(root):
    for pattern in ("lib/*.cpp", "lib/*.qpp", "lib/*.ypp", "lib/*.lpp", "include/qore/**/*.h",
            "modules/*/src/**/*"):
        for path in sorted(root.glob(pattern)):
            if path.suffix in (".cpp", ".qpp", ".ypp", ".lpp", ".h", ".cc", ".hpp", ".c"):
                yield path.relative_to(root).as_posix(), without_comments(path.read_text(errors="replace"))


def literal_errors(name, text):
    if name == "lib/ql_debug.cpp":
        # the self-tests of the library compare codes; a raise call is still an error
        return [f"{name}:{n}: {line.strip()}" for n, line in enumerate(text.split("\n"), 1)
            if CODE.search(line) and RAISE.search(line)]
    allowed = [re.compile(pattern) for pattern, _ in LITERALS.get(name, [])]
    return [f"{name}:{n}: {line.strip()}" for n, line in enumerate(text.split("\n"), 1)
        if CODE.search(line) and not any(a.search(line.strip()) for a in allowed)]


def arguments(text, pos):
    """the arguments of the call whose list starts at pos"""
    rv = []
    depth = 0
    start = pos
    for m in re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[()\[\]{},]').finditer(text, pos):
        c = m.group()
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if not depth:
                rv.append(text[start:m.start()])
                break
            depth -= 1
        elif c == "," and not depth:
            rv.append(text[start:m.start()])
            start = m.end()
    return [" ".join(a.split()) for a in rv]


def runtime_code(args):
    """the expression of the code of a raise call, or None for a literal, a constant, a declaration or no code"""
    if not args or not args[0]:
        return None
    code = args[0]
    if len(args) > 1 and re.search(r"loc\b|Location|getLoc|\bloc[a-z_]*$|\*l$", code) and code[0] != '"':
        code = args[1]
    if re.match(r'"|[A-Z][A-Z0-9_]{3,}$|(?:const )?(?:char|QoreProgramLocation|QoreStringNode|QoreException|'
            r'QoreListNode)\b', code) or re.match(r'[^?]+\?\s*"[^"]*"\s*:\s*"[^"]*"$', code):
        return None
    return code


def runtime_codes(root):
    rv = set()
    for name, text in sources(root):
        for m in RAISE.finditer(text):
            if code := runtime_code(arguments(text, m.end())):
                rv.add((name, code))
    return sorted(rv)


def read_list(text):
    rv = {}
    for line in text.split("\n"):
        if line and line[0] != "#":
            name, code, reason = (f.strip() for f in line.split(" | "))
            if not reason or (name, code) in rv:
                raise ValueError(f"no reason, or a second line: {line}")
            rv[(name, code)] = reason
    return rv


class TestAccessRefusals(unittest.TestCase):
    def test_codes(self):
        self.assertEqual([], [e for name, text in sources(ROOT) for e in literal_errors(name, text)],
            "raise the refusal of an access with qore_raise_access_refusal()")

    def test_every_allowed_literal_is_there(self):
        texts = dict(sources(ROOT))
        for name, rows in LITERALS.items():
            lines = [line.strip() for line in texts[name].split("\n") if CODE.search(line)]
            for pattern, reason in rows:
                self.assertTrue(any(re.search(pattern, line) for line in lines), f"{name}: {pattern}")
                self.assertTrue(reason)

    def test_runtime_codes(self):
        known = read_list(LIST.read_text())
        found = set(runtime_codes(ROOT))
        self.assertEqual([], sorted(found - set(known)), f"new codes that are no literals: add them to {LIST.name} "
            "with the reason, or raise a refusal with qore_raise_access_refusal()")
        self.assertEqual([], sorted(set(known) - found), f"lines in {LIST.name} that nothing in the sources has")

    def test_the_check_itself(self):
        def errors(text, name="lib/x.cpp"):
            return literal_errors(name, without_comments(text))
        self.assertEqual(1, len(errors('xsink->raiseException("NETWORK-ACCESS-DENIED", "no");')))
        self.assertEqual(1, len(errors('static const char* err = "PROCESS-ACCESS-DENIED";')))
        self.assertEqual(1, len(errors('#define DENIED "DATASOURCE-ACCESS-DENIED"')))
        self.assertEqual(1, len(errors('xsink->raiseExceptionArg(\n    "FILESYSTEM-ACCESS-DENIED", arg, "no");')))
        self.assertEqual(1, len(errors('xsink.raiseException("NETWORK-ACCESS-DENIED", "x");', "lib/ql_debug.cpp")))
        self.assertEqual([], errors('//! @throw NETWORK-ACCESS-DENIED refused\n/* FILESYSTEM-ACCESS-DENIED */'))
        self.assertEqual([], errors('xsink->raiseException("SANDBOX-ACCESS-DENIED", "no");'))

        def codes(text):
            return [runtime_code(arguments(text, m.end())) for m in RAISE.finditer(text)]
        self.assertEqual(["err"], codes('xsink->raiseException(err, "x, y");'))
        self.assertEqual(["f(a, b).c_str()"], codes('xsink->raiseException(f(a, b).c_str(), "x");'))
        self.assertEqual(["err"], codes('xsink->raiseException(*loc, err, "x");'))
        self.assertEqual([None], codes('xsink->raiseErrnoException("X-ERROR", errno, "x");'))
        self.assertEqual([None], codes('xsink->raiseException(a ? "X-ERROR" : "Y-ERROR", "x");'))
        self.assertEqual(['a ? b : "Y-ERROR"'], codes('xsink->raiseException(a ? b : "Y-ERROR", "x");'))


if __name__ == "__main__":
    unittest.main()
