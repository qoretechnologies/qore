#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The builtin poll operation classes end in the same way with and without their destructor.

An async I/O controller that continues a poll operation cancels it when its object is deleted.  The destructor of the
class reports the deletion (qore_socket_poll_op_object_deleted(), or qore_poll_op_qore_object_deleted() for an operation
implemented in Qore); for an object whose destructor is not run, KeyList::releaseWithoutDestructor()
(lib/QoreObject.cpp) does it for each private data that is a SocketPollOperationBase, and for the private data of
AbstractPollOperation itself.  This check fails in both directions:
- a class whose destructor reports the deletion of its operation is not a builtin class derived from
  SocketPollOperationBase: the core does not find its operation where a controller takes it from;
- a class derived from SocketPollOperationBase or AbstractPollOperation has private data that is not a
  SocketPollOperationBase, or a destructor that does not report the deletion.

Usage: test_poll_operation_release.py [-v]
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

QCLASS = re.compile(r"^qclass\s+([A-Za-z_]\w*)(?:<[^>]*>)?\s*\[(.*?)\];", re.M | re.S)
ARG = re.compile(r"\barg\s*=\s*([A-Za-z_][\w:]*)\s*\*\s*(\w+)")
VPARENT = re.compile(r"\bvparent\s*=\s*([A-Za-z_]\w*)")
DESTRUCTOR = re.compile(r"^([A-Za-z_]\w*)::destructor\(\)[^{;]*\{(.*?)^\}", re.M | re.S)
REPORT = re.compile(r"\bqore_socket_poll_op_object_deleted\(\s*(\w+)\s*\)")
QORE_REPORT = re.compile(r"\bqore_poll_op_qore_object_deleted\(")
CXX_CLASS = re.compile(r"\bclass\s+(?:DLL(?:LOCAL|EXPORT)\s+)?([A-Za-z_]\w*)\s*(?:final\s*)?:\s*([^{;]*)\{")
PUBLIC_BASE = re.compile(r"\bpublic\s+(?:virtual\s+)?([A-Za-z_]\w*)")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)

BASE = "SocketPollOperationBase"
QORE_BASE = "AbstractPollOperation"


def strip_comments(text):
    """Removes the comments, so that a name in one does not count."""
    return COMMENT.sub(" ", text)


def derived_types(texts, base):
    """Returns the C++ classes that have the base class as a public base, directly or not, with the class itself."""
    bases = {}
    for text in texts:
        for m in CXX_CLASS.finditer(text):
            bases.setdefault(m[1], set()).update(PUBLIC_BASE.findall(m[2]))
    rv = {base}
    while True:
        more = {name for name, parents in bases.items() if parents & rv} - rv
        if not more:
            return rv
        rv |= more


def check(qpp_texts, cxx_texts):
    """Returns the errors, and the names of the operation classes that were checked."""
    qpp_texts = [strip_comments(t) for t in qpp_texts]
    types = derived_types([strip_comments(t) for t in cxx_texts] + qpp_texts, BASE)
    classes = {}
    destructors = {}
    for text in qpp_texts:
        for m in QCLASS.finditer(text):
            arg = ARG.search(m[2])
            parent = VPARENT.search(m[2])
            classes[m[1]] = (arg[1] if arg else None, arg[2] if arg else None, parent[1] if parent else None)
        for m in DESTRUCTOR.finditer(text):
            destructors[m[1]] = m[2]
    errors = []
    checked = set()
    for name, (ctype, var, parent) in sorted(classes.items()):
        body = destructors.get(name, "")
        reported = REPORT.findall(body)
        # the abstract base class of the C++ operations has no object of its own
        if name != BASE and parent in (BASE, QORE_BASE):
            checked.add(name)
            if ctype not in types:
                errors.append(f"{name}: its private data ({ctype}) is not a {BASE}: its operation is not canceled if "
                    "its destructor is not run")
            if reported != [var]:
                errors.append(f"{name}: its destructor does not report the deletion of its operation \"{var}\" with "
                    "qore_socket_poll_op_object_deleted()")
        elif reported:
            errors.append(f"{name}: its destructor reports the deletion of a poll operation, but the class is not "
                f"derived from {BASE} with vparent: its operation is not found if its destructor is not run")
        if name == QORE_BASE:
            checked.add(name)
            if not QORE_REPORT.search(body):
                errors.append(f"{name}: its destructor does not call qore_poll_op_qore_object_deleted()")
        elif QORE_REPORT.search(body):
            errors.append(f"{name}: only the destructor of {QORE_BASE} calls qore_poll_op_qore_object_deleted()")
    return errors, checked


def read(patterns):
    """Returns the texts of the files."""
    return [path.read_text(encoding="utf-8", errors="replace") for pattern in patterns
        for path in sorted(ROOT.glob(pattern))]


class PollOperationReleaseTest(unittest.TestCase):
    """Checks the sources, and that the check sees each kind of error."""

    QPP = """
qclass GoodOp [ns=Qore; arg=GoodPriv* priv; vparent=SocketPollOperationBase<auto>];
GoodOp::destructor() {
    qore_socket_poll_op_object_deleted(priv);
    priv->deref(xsink);
}
"""
    CXX = "class DLLLOCAL Middle : public SocketPollOperationBase {};\nclass GoodPriv final : public Middle {};"

    def test_sources(self):
        """The classes of the library and of the modules in this repository follow the rule."""
        errors, checked = check(read(("lib/*.qpp", "modules/*/src/**/*.qpp")),
            read(("include/qore/*.h", "include/qore/intern/*.h", "lib/*.cpp", "lib/*.h", "modules/*/src/**/*.h",
                "modules/*/src/**/*.cpp")))
        self.assertEqual([], errors)
        # the scan reads the declarations: a few classes of different files
        for name in ("AbstractPollOperation", "DelegatingPollOperation", "FilePollOperation",
                "FtpPortAcceptPollOperation", "PollPipeline", "SocketPollOperation"):
            self.assertIn(name, checked)

    def test_core(self):
        """The core makes the calls of the destructors."""
        text = strip_comments((ROOT / "lib/QoreObject.cpp").read_text(encoding="utf-8"))
        start = text.index("void KeyList::releaseWithoutDestructor(")
        body = text[start:text.index("\n}\n", start)]
        for call in ("qore_poll_op_release_members(", "qore_socket_poll_op_object_deleted(",
                "qore_poll_op_qore_object_deleted("):
            self.assertIn(call, body)

    def test_accepted(self):
        """An indirect base class is found."""
        self.assertEqual(([], {"GoodOp"}), check([self.QPP], [self.CXX]))

    def test_foreign_data(self):
        """Private data of another type is an error."""
        errors, _ = check([self.QPP], ["class GoodPriv : public AbstractPrivateData {};"])
        self.assertEqual(1, len(errors))
        self.assertIn("is not a SocketPollOperationBase", errors[0])

    def test_silent_destructor(self):
        """A destructor that reports nothing, or only in a comment, is an error."""
        errors, _ = check([self.QPP.replace("    qore_socket", "    // qore_socket")], [self.CXX])
        self.assertEqual(1, len(errors))
        self.assertIn("does not report the deletion", errors[0])

    def test_other_class(self):
        """A class that reports an operation and is not derived from the base class is an error."""
        errors, _ = check([self.QPP.replace(" vparent=SocketPollOperationBase<auto>", "")], [self.CXX])
        self.assertEqual(1, len(errors))
        self.assertIn("is not derived from", errors[0])

    def test_qore_report(self):
        """Only AbstractPollOperation reports by the object."""
        errors, _ = check([self.QPP.replace("priv->deref(xsink);", "qore_poll_op_qore_object_deleted(self);")],
            [self.CXX])
        self.assertEqual(1, len(errors))
        self.assertIn("only the destructor of AbstractPollOperation", errors[0])


if __name__ == "__main__":
    unittest.main()
