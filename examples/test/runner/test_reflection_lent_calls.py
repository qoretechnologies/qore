#!/usr/bin/env python3
"""Every reflection call that runs code of another Program records it as a lent Program call first (qore#8670).

A call with Program::callFunction() or another call method of a Program object is recorded as a lent Program call in
the context of the calling code (QoreLentProgramInfoHelper, qore#7678): the code of the Program called then answers the
questions of external information for the caller.  The reflection API enters the Program of the code that it calls
(QoreExternalProgramContextHelper) before the call, and the decision of the record must be made before that entry,
in the caller's context: each reflection entry that runs code constructs QoreReflectionLentCallHelper before it enters
the Program.

This test requires it in every function of the reflection module's sources (modules/reflection/src/*.qpp) and of
lib/QoreReflection.cpp that enters a Program (QoreExternalProgramContextHelper or ProgramThreadCountContextHelper) and
runs code there (one of the calls in CODE_MARKERS), except for the functions named in EXEMPT, each with its reason; it
also checks that the checker finds a function from which the helper has been removed.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]

#! the calls that run code of the Program that a reflection entry has entered
CODE_MARKERS = re.compile(
    r"\bQoreReflectionCallCheckHelper\b"
    r"|\bevalFunction\("
    r"|\bexecConstructor(?:Variant)?\("
    r"|\bexecCopy\("
    r"|\bevalMethod(?:Variant)?\("
    r"|\bevalStaticMethod(?:Variant)?\("
    r"|\bevalPseudoMethod\("
    r"|\bqore_lexical_reflection_(?:function|method|construct|copy|pseudo)\("
    r"|\bdoRuntimeCast(?:WithOverrides)?\("
    r"|\bgetDefaultValue\(\*"
    r"|\bdoDelete\("
)

#! the entries into a Program
ENTRY = re.compile(r"\b(?:QoreExternalProgramContextHelper|ProgramThreadCountContextHelper)\b")

HELPER = "QoreReflectionLentCallHelper"

#! functions that need no helper: "file:function" -> reason
EXEMPT = {
    "lib/QoreReflection.cpp:QoreExternalMethodFunction::evalNormalMethod": "the C++ API of a method call for modules "
        "(not a reflection call): it has no reflection caller to record the call for",
    "lib/QoreReflection.cpp:QoreExternalMethodFunction::evalStaticMethod": "the C++ API of a method call for modules "
        "(not a reflection call): it has no reflection caller to record the call for",
}


def blocks(text):
    """Yields (header, body start, body end) of the top-level brace blocks, skipping comments and literals"""
    i, n, depth, last_end, start = 0, len(text), 0, 0, None
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            if depth == 0:
                last_end = i
            continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        if c == "{":
            if depth == 0:
                start = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                yield text[last_end:start], start, i + 1
                last_end = i + 1
        elif c in ";" and depth == 0:
            last_end = i + 1
        elif c == "#" and depth == 0 and (i == 0 or text[i - 1] == "\n"):
            # a preprocessor line ends the header of the next block
            j = text.find("\n", i)
            i = n if j < 0 else j
            last_end = i
            continue
        i += 1


def function_name(header):
    """Returns the name of the function whose header is given, or None if the block is not a function"""
    header = re.sub(r"//[^\n]*", "", header)
    m = re.search(r"([\w:~]+)\s*\(", header)
    if not m or re.match(r"\s*(?:class|struct|namespace|enum|union)\b", header):
        return None
    return m.group(1)


def strip_comments(text):
    """Returns the text with its comments replaced by spaces, so that a name in a comment is not taken for code"""
    return re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def has_helper(code, entry):
    """Returns True if the code before the entry constructs the helper for the Program that the entry enters"""
    m = re.match(r"QoreExternalProgramContextHelper\s+\w+\(\s*xsink\s*,\s*([^;]*?)\s*\);", code[entry.start():])
    target = re.escape(m.group(1)) if m else r"[^;]*?"
    return re.search(r"\b%s\s+\w+\(\s*caller\s*,\s*%s\s*,\s*xsink\s*\);" % (HELPER, target),
        code[:entry.start()]) is not None


def missing_helpers(rel, text):
    """Returns the functions of the source that enter a Program and run code there without the helper before"""
    rv = []
    for header, start, end in blocks(text):
        name = function_name(header)
        if not name:
            continue
        body = strip_comments(text[start:end])
        entry = ENTRY.search(body)
        if not entry or not CODE_MARKERS.search(body):
            continue
        if has_helper(body, entry):
            continue
        rv.append("%s:%s" % (rel, name))
    return rv


def sources():
    """Returns the sources to check, by path relative to the repository's root"""
    src = ROOT / "modules/reflection/src"
    rv = sorted(src.glob("*.qpp")) + sorted(src.glob("*.cpp")) + [ROOT / "lib/QoreReflection.cpp"]
    return [(str(p.relative_to(ROOT)), p.read_text()) for p in rv]


class ReflectionLentCallsTest(unittest.TestCase):
    def test_every_call_entry_records_the_lent_call(self):
        missing = []
        for rel, text in sources():
            missing += [f for f in missing_helpers(rel, text) if f not in EXEMPT]
        self.assertEqual([], missing, "reflection entries that run code of another Program without "
            "QoreReflectionLentCallHelper before they enter it (qore#8670): construct it before the Program is "
            "entered, or add the function to EXEMPT with the reason")

    def test_exempt_entries_exist(self):
        found = set()
        for rel, text in sources():
            found.update(missing_helpers(rel, text))
        self.assertEqual([], sorted(set(EXEMPT) - found), "EXEMPT names functions that need no exemption")

    def test_call_entries_found(self):
        # the checker sees the call entries of the reflection module: each of these has the helper, and the checker
        # reports it once the helper is removed
        text = (ROOT / "modules/reflection/src/QC_Function.qpp").read_text()
        self.assertEqual([], missing_helpers("QC_Function.qpp", text))
        removed = re.sub(r"[ \t]*QoreReflectionLentCallHelper lent_call\([^;]*\);\n", "", text)
        self.assertNotEqual(text, removed)
        self.assertEqual(["QC_Function.qpp:Function_call_VV_impl",
            "QC_Function.qpp:Function_callArgs_C15_softlist_auto__impl"], missing_helpers("QC_Function.qpp", removed))

    def test_helper_after_entry(self):
        # a helper constructed after the entry is decided in the Program entered, which is the defect of qore#8670
        text = """static QoreValue f(QoreReflectionFunction* f, ExceptionSink* xsink) {
    QoreReflectionCaller caller;
    QoreExternalProgramContextHelper tch(xsink, f->pgm);
    QoreReflectionLentCallHelper lent_call(caller, f->pgm, xsink);
    return f->f->evalFunction(nullptr, nullptr, f->pgm, f->ns, caller, xsink);
}
"""
        self.assertEqual(["t.qpp:f"], missing_helpers("t.qpp", text))

    def test_helper_in_comment_or_for_another_program(self):
        # the helper named in a comment, or constructed for another Program than the one entered, does not count
        text = """static QoreValue f(QoreReflectionFunction* f, ExceptionSink* xsink) {
    QoreReflectionCaller caller;
    // QoreReflectionLentCallHelper lent_call(caller, f->pgm, xsink);
    QoreExternalProgramContextHelper tch(xsink, f->pgm);
    return f->f->evalFunction(nullptr, nullptr, f->pgm, f->ns, caller, xsink);
}

static QoreValue g(QoreReflectionFunction* f, QoreProgram* other, ExceptionSink* xsink) {
    QoreReflectionCaller caller;
    QoreReflectionLentCallHelper lent_call(caller, other, xsink);
    QoreExternalProgramContextHelper tch(xsink, f->pgm);
    return f->f->evalFunction(nullptr, nullptr, f->pgm, f->ns, caller, xsink);
}
"""
        self.assertEqual(["t.qpp:f", "t.qpp:g"], missing_helpers("t.qpp", text))


if __name__ == "__main__":
    unittest.main()
