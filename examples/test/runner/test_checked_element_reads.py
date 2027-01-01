#!/usr/bin/env python3
"""Finds C++ expressions that read an element or member of a container as a node without checking its type (#9759).

QoreValue::get<T>() does not check the type of a value, and the declared type of a list or hash does not say what its
elements hold: with %allow-weak-references an element can be a weak reference.  An expression such as
l->retrieveEntry(i).get<const QoreHashNode>() therefore ends the process for such an element.  Data that comes from a
caller is read with QoreCheckedValueHolder (include/qore/QoreValue.h) instead.

The places that read values that the library made itself are listed in OWN_DATA with the reason; the number of them in a
file must match, so that a new one is looked at and a removed one is taken from the list.

Only a read and its get<Node>() in one expression are found, with the functions in READERS or a list or hash
iterator that is a variable of the file. Not found: a value that is kept in a variable first (QoreValue v =
l->retrieveEntry(i); v.get<QoreHashNode>()), getKeyValueExistence(), a cast of getInternalNode(), an iterator used
through a pointer, a range-based for loop, and a read in a function that returns the value.
So a file without a finding can still have one.
"""

import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]

READERS = ("retrieveEntry", "getKeyValue", "getValueKeyValue", "getReferencedEntry", "getReferencedKeyValue")
NODES = r"(?:const\s+)?(?:Qore\w+|DateTimeNode|BinaryNode)\s*(?:const\s*)?\*?"
READ = re.compile(r"\b(?:%s)\s*\(" % "|".join(READERS))
GET = re.compile(r"\s*(?:\.|->)\s*(?:template\s+)?get\s*<\s*%s\s*>\s*\(" % NODES)
ITERATOR_NAME = re.compile(r"\b(?:Const)?(?:Reverse)?(?:List|Hash)Iterator\s+(\w+)\s*[({;]")
ITERATOR = r"\b(?:%%s)\s*\.\s*(?:getValue|get)\s*\(\s*\)\s*\.\s*(?:template\s+)?get\s*<\s*%s\s*>\s*\(" % NODES

# file: (number of reads, reason)
OWN_DATA = {
    "lib/AsyncIoControllerPriv.cpp": (2,
        "debug hook: the type of the first object is checked, the list is made by the test's own code"),
    "lib/Datasource.cpp": (5,
        "lists and hashes that the library makes, or a type check on the same line"),
    "lib/DatasourcePool.cpp": (1,
        "the configuration hash that the pool's own data source returns"),
    "lib/ExceptionSink.cpp": (4,
        "the call stack of an exception, made by the library; the suggestions have a type check on the same line"),
    "lib/ModuleManager.cpp": (1,
        "the hashes of the child modules in a listing entry, made by the library for this entry"),
    "lib/NewComplexTypeNode.cpp": (1,
        "the type of the element is checked just above"),
    "lib/QC_DebugProgram.qpp": (1,
        "the list of Program objects that the library makes"),
    "lib/QC_DelegatingPollOperation.qpp": (1,
        "debug hook with a type check on the same line"),
    "lib/QC_GetOpt.qpp": (2,
        "the list of errors that GetOpt makes"),
    "lib/QC_Http3ClientPollOperationBase.qpp": (1,
        "the response hash that the operation makes"),
    "lib/QoreException.cpp": (1,
        "the call stack of an exception, made by the library"),
    "lib/ql_debug.cpp": (5,
        "debug hooks: values made by the library, a type check on the same line, or arguments of a test"),
    "lib/ql_thread.qpp": (1,
        "the call stacks of all threads, made by the library"),
    "include/qore/intern/QoreHashListIterator.h": (1,
        "the type of the member is checked just above"),
    "modules/avro/src/AvroSchema.cpp": (1,
        "the type of the element is checked just above"),
    "modules/json/src/QC_JsonSchema.qpp": (2,
        "the hash of errors that the validator makes"),
    "modules/json/src/ql_toon.qpp": (6,
        "toon_array_form(), toon_array_form_44() and toon_build_field_tree_44() read the type of every element or "
        "member before the tabular form is chosen"),
    "modules/krb5/src/krb5-module.cpp": (2,
        "the network configuration hash that the sandbox manager makes"),
    "modules/ml/src/MLPipeline.cpp": (4,
        "the list of PCA results that the model makes"),
    "modules/mongodb/src/QoreMongoStream.cpp": (2,
        "the network configuration hash that the sandbox manager makes"),
    "modules/logger_bin/src/QoreLoggerAppender.cpp": (4,
        "the list of filters, which the appender makes itself from checked arguments"),
    "modules/reflection/src/QC_CopyMethod.qpp": (1,
        "the declared object argument of the method, not an element of a caller's list"),
    "modules/reflection/src/QC_CopyMethodVariant.qpp": (1,
        "the declared object argument of the method, not an element of a caller's list"),
}


def strip(text):
    """Blanks comments and the contents of literals, keeping the positions of the lines."""
    def blank(m):
        t = m.group(0)
        if t[0] in "\"'":
            return t[0] + re.sub(r"[^\n]", " ", t[1:-1]) + t[0]
        return re.sub(r"[^\n]", " ", t)
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', blank, text, flags=re.S)


def reads(text):
    """Gives the line numbers of the unchecked reads."""
    text = strip(text)
    found = set()
    for m in READ.finditer(text):
        depth = 1
        pos = m.end()
        while pos < len(text) and depth:
            depth += {"(": 1, ")": -1}.get(text[pos], 0)
            pos += 1
        if GET.match(text, pos):
            found.add((text.count("\n", 0, m.start()) + 1, m.start()))
    # an l-value helper has a getValue() too: only the variables declared as iterators are looked at
    names = set(ITERATOR_NAME.findall(text))
    if names:
        for m in re.finditer(ITERATOR % "|".join(sorted(names)), text):
            found.add((text.count("\n", 0, m.start()) + 1, m.start()))
    return [line for line, _ in sorted(found)]


def sources():
    for top in ("lib", "include", "modules"):
        for path in sorted((ROOT / top).rglob("*")):
            rel = path.relative_to(ROOT)
            if path.suffix in (".cpp", ".qpp", ".h", ".cc") and path.is_file() \
                    and not {"test", "third_party", "grammars"} & set(rel.parts):
                yield rel.as_posix(), path


class CheckedElementReads(unittest.TestCase):
    def test_reads(self):
        problems = []
        seen = {}
        for rel, path in sources():
            lines = reads(path.read_text(encoding="utf-8", errors="replace"))
            if lines:
                seen[rel] = lines
        for rel, lines in seen.items():
            allowed = OWN_DATA.get(rel, (0, ""))[0]
            if len(lines) != allowed:
                problems.append("%s: %d reads of an element or member as a node without a type check, %d listed "
                                "(lines %s)" % (rel, len(lines), allowed, ", ".join(map(str, lines))))
        problems += ["%s: listed, but has no such read" % rel for rel in OWN_DATA if rel not in seen]
        self.assertFalse(problems, "read data of a caller with QoreCheckedValueHolder; list a read of the library's "
                         "own data in OWN_DATA with the reason:\n" + "\n".join(problems))

    def test_reasons(self):
        for rel, (count, reason) in OWN_DATA.items():
            self.assertGreater(count, 0, rel)
            self.assertGreater(len(reason), 20, rel)

    def test_detection(self):
        for bad in ("l->retrieveEntry(i).get<const QoreHashNode>()", "h->getKeyValue(\"a)\").get<QoreListNode>();",
                    "h->getKeyValue(\n    k(\"x\"))\n    .get<QoreObject>()",
                    "ConstListIterator li(l); li.getValue().get<QoreHashNode>()",
                    "ConstHashIterator hi(h);\nhi.get().get<const QoreHashNode>()",
                    "(*l)->retrieveEntry(f(i, 1)).get<BinaryNode>()"):
            self.assertEqual(len(reads(bad)), 1, bad)
        for good in ("// l->retrieveEntry(i).get<QoreHashNode>()", "h->getKeyValue(\"a\").getAsBigInt()",
                     "holder.resolve<const QoreHashNode>(l->retrieveEntry(i), \"E\", \"x\")", "v.get<QoreHashNode>()",
                     "LValueHelper val(e, xsink); val.getValue().get<QoreListNode>()",
                     "\"l->retrieveEntry(i).get<QoreHashNode>()\"", "h->getKeyValue(\"n\").get<int64>()"):
            self.assertEqual(reads(good), [], good)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]] + sys.argv[1:])
