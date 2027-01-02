#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""What the destructor of a builtin class does is also done for an object that ends without its destructor.

The destructor of a class is not run if the constructor or copy() of the object failed, or if it could not be called.
What it does besides the release of its private data (waking the threads that wait on the object, releasing a lock,
closing a connection) is then done by AbstractDestructorPrivateData::objectReleased(), or by
KeyList::releaseWithoutDestructor() (lib/QoreObject.cpp) itself.

This check fails for a class whose destructor does more than release its private data if nothing of the following holds:
- its private data is of a type derived from AbstractDestructorPrivateData;
- it is a poll operation, for which test_poll_operation_release.py checks the calls;
- it is listed in OTHER, with where the work is done, or why there is none.
An entry of OTHER that is not needed is an error too.

Usage: test_destructor_release.py [-v]
"""

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_poll_operation_release import ARG, DESTRUCTOR, QCLASS, check, derived_types, read, strip_comments

BASE = "AbstractDestructorPrivateData"
# a statement that only releases the private data, or that prints a debugging message
RELEASE = re.compile(r"\w+->deref\((?:xsink)?\)|printd\(.*\)|assert\(false\)|", re.S)

# the end of a statement; one in a string is not at the end of a line
END = re.compile(r";[ \t]*(?:\n|$)")

OTHER = {
    # the public type keeps its layout, and the objects of the class have a derived type
    "Counter": "QoreObjectPrivateData",
    "Mutex": "QoreObjectPrivateData",
    "RWLock": "QoreObjectPrivateData",
    "Queue": "QoreObjectQueue",
    "FutureImpl": "qore_future_private::ObjectFuture",
    "Promise": "QoreObjectPromise",
    "AbstractThreadResource": "AbstractQoreThreadResource",
    # KeyList::releaseWithoutDestructor() does it
    "Socket": "qore_socket_object_ended()",
    "HTTPClient": "qore_http_client_object_ops::cleanup()",
    # the release of the private data does it
    "TreeMap": "TreeMapData::deref() releases the values",
    "SQLStatement": "QoreSQLStatement::deref() gives its data to the connection",
    "SandboxNetworkLease": "QoreSandboxNetworkLease::deref() revokes the lease",
    "LazySharedValue": "QoreLazySharedBase::cleanup() detaches the object from the scans",
    "LazySharedMap": "QoreLazySharedBase::cleanup() detaches the object from the scans",
    # open
    "Program": "an own change: the end of a Program without its destructor",
}


def find(qpp_texts, cxx_texts, other):
    """Returns the errors, and the names of the classes whose destructor does more than release the private data."""
    qpp_texts = [strip_comments(t) for t in qpp_texts]
    types = derived_types([strip_comments(t) for t in cxx_texts] + qpp_texts, BASE)
    operations = check(qpp_texts, cxx_texts)[1]
    data = {}
    for text in qpp_texts:
        for m in QCLASS.finditer(text):
            arg = ARG.search(m[2])
            data[m[1]] = arg[1] if arg else None
    errors = []
    found = set()
    for text in qpp_texts:
        for m in DESTRUCTOR.finditer(text):
            if all(RELEASE.fullmatch(s.strip()) for s in END.split(m[2])):
                continue
            name = m[1]
            found.add(name)
            covered = data.get(name) in types or name in operations
            if name in other:
                if covered:
                    errors.append(f"{name}: its entry in OTHER is not needed")
            elif not covered:
                errors.append(f"{name}: its destructor does more than release its private data ({data.get(name)}), "
                    f"which is not derived from {BASE}: nothing does it if the destructor is not run")
    errors += [f"{name}: listed in OTHER, but its destructor does nothing else, or there is none"
        for name in sorted(set(other) - found)]
    return errors, found


class DestructorReleaseTest(unittest.TestCase):
    """Checks the sources, and that the check sees each kind of error."""

    QPP = """
qclass Held [ns=Qore; arg=HeldPriv* h];
Held::destructor() {
    h->wake(xsink);
    h->deref(xsink);
}
qclass Plain [ns=Qore; arg=PlainPriv* p];
Plain::destructor() {
    printd(5, "destructor; %p\\n", p);
    p->deref(xsink);
}
"""
    CXX = "class HeldPriv : public AbstractPrivateData, public AbstractDestructorPrivateData {};"

    def test_sources(self):
        """The builtin classes follow the rule."""
        errors, found = find(read(("lib/*.qpp",)), read(("include/qore/*.h", "include/qore/intern/*.h", "lib/*.cpp",
            "lib/*.h")), OTHER)
        self.assertEqual([], errors)
        for name in ("AutoLock", "Channel", "Datasource", "EventLoop", "FtpClient", "ThreadPool", "WaitGroup"):
            self.assertIn(name, found)

    def test_types(self):
        """The types named in OTHER exist and have the base class, and the core makes the calls named there."""
        text = "\n".join(strip_comments(t) for t in read(("include/qore/intern/*.h", "lib/*.qpp")))
        types = derived_types([text], BASE)
        for name in ("QoreObjectPrivateData", "QoreObjectQueue", "ObjectFuture", "QoreObjectPromise",
                "AbstractQoreThreadResource"):
            self.assertIn(name, types)
        core = strip_comments(read(("lib/QoreObject.cpp",))[0])
        for call in ("qore_socket_object_ended(", "qore_http_client_object_ops("):
            self.assertIn(call, core)

    def test_accepted(self):
        """A type with the base class is accepted, and a destructor that only releases is not looked at."""
        self.assertEqual(([], {"Held"}), find([self.QPP], [self.CXX], {}))

    def test_missing(self):
        """A type without the base class is an error, unless the class is listed."""
        cxx = "class HeldPriv : public AbstractPrivateData {};"
        errors, _ = find([self.QPP], [cxx], {})
        self.assertEqual(1, len(errors))
        self.assertIn("Held: its destructor does more", errors[0])
        self.assertEqual([], find([self.QPP], [cxx], {"Held": "reason"})[0])

    def test_stale(self):
        """An entry that is not needed is an error."""
        errors, _ = find([self.QPP], [self.CXX], {"Held": "reason", "Plain": "reason"})
        self.assertEqual(2, len(errors))


if __name__ == "__main__":
    unittest.main()
