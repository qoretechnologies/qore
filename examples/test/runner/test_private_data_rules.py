#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Reports the builtin classes with private data that the value-aware registration checks refuse (qore#7745).

An object that holds the private data of a builtin class is accepted in a process-wide registration of code that a
trusted (governed) sandbox governs only if the class declares that its private data holds no Qore objects, closures or
call references (scalar values only; the qpp class flag "noQoreValues") or registers a visitor of the values that it
holds (the qpp class property "values_visitor") and declares that its objects are registrable (the qpp class flag
"registrable"; a visitor alone makes the private data readable only for the checks of code that no sandbox governs,
qore#6948); the private data of any other class is refused, as the checks cannot
walk it (see
design/module-sandboxing-audit-guide.md).  A registration of code that no sandbox governs refuses an object that
reaches such a class too, such as a logger whose appender has a connection (qore#9868).  This check therefore fails for
a qpp class with private data ("arg=") that declares neither, unless CLASSES_WITHOUT_RULE names it with the reason.  It
also fails if the declarations cannot be read, if a declared rule names no private data, or if a poll operation class
of libqore declares no rule: a registration would then refuse a running HttpServer (qore#9732).

Usage: test_private_data_rules.py [-v]
"""

from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[3]

# a qpp class declaration: the name and the bracketed properties, which can span lines
QCLASS = re.compile(r"^qclass\s+([A-Za-z_]\w*)(?:<[^>]*>)?\s*\[(.*?)\];", re.M | re.S)

# the poll operation classes that have no rule yet, whose objects stay refused (qore#9732).  A class that gets its
# rule must be removed here
POLL_OPERATIONS_WITHOUT_RULE = {
    "FilePollOperation",
    "FtpControlPollOperation",
    "FtpDataPollOperation",
    "FtpPortAcceptPollOperation",
    "PollPipeline",
}
# the classes with private data that have no rule, by the reason: every registration refuses their objects, and every
# object that reaches one.  A new class needs a rule; it is added here only if a registered object has no reason to
# reach it.  A class that gets its rule must be removed here
CLASSES_WITHOUT_RULE = {
    "a capability, which a registration must not hand to other code":
        """
        CancellationScope HostAttestation HostAttestationSnapshot SandboxNetworkLease
        """,
    "holds objects, a callback or a value, and has no visitor yet":
        """
        AvroSchema DatasourceCreatorSnapshot EventLoop JsonSaxParser MLPipeline YamlSaxParser
        """,
    "holds a statement and its datasource, which belong to the transaction of a thread":
        """
        AbstractSQLStatement SQLStatement
        """,
    "controls or observes the code of a Program":
        """
        Breakpoint CallContext DebugProgram ProgramControl
        """,
    "never has an object: the constructor always throws":
        """
        AsyncIoController
        """,
    "an operation of one transfer, or a pipeline, whose fields were not reviewed yet "
    "(POLL_OPERATIONS_WITHOUT_RULE)":
        """
        FilePollOperation FtpControlPollOperation FtpDataPollOperation FtpPortAcceptPollOperation PollPipeline
        """,
    "used by the thread or the call that made it, not kept by an object that is registered":
        """
        ChannelIterator ColumnarResult Http1Connection Scanner SqlMutationDeclaration
        """,
    "describes the code of a Program, whose sandbox a rule would have to judge":
        """
        AbstractClass AbstractClassMember AbstractConstant AbstractMember AbstractMethod AbstractMethodVariant
        AbstractReflectionFunction AbstractVariant ClassConstant Constant ConstructorMethod ConstructorMethodVariant
        CopyMethod CopyMethodVariant DestructorMethod DestructorMethodVariant Enum EnumMember FunctionVariant
        GlobalVar NormalMember NormalMethodVariant PluginRegistry PseudoMethod PseudoMethodVariant StaticMember
        StaticMethodVariant
        """,
    "a class of a binary module whose private data was not reviewed yet":
        """
        AvroFileReader AvroFileWriter DataFrame GroupedDataFrame GssAcceptorContext GssClientContext JsonRpcClient
        JsonStreamWriter MongoClient MongoCollection MongoDatabase OnnxIoBinding OnnxSessionLease OnnxSessionPool
        Tensor TextFeatures YamlDocumentIterator YamlStreamWriter
        """,
}

# the visitor of the poll operation classes: it knows the C++ operations, and refuses those that it does not know
POLL_OPERATION_VISITOR = re.compile(r"(^|;)\s*values_visitor\s*=\s*qore_poll_operation_check_values\s*(;|$)")


def qpp_classes(root):
    """Returns (file, class, properties) for every qpp class declaration of libqore and the binary modules."""
    files = sorted(root.glob("lib/*.qpp")) + sorted(root.glob("modules/*/src/*.qpp"))
    rv = []
    for f in files:
        text = f.read_text(encoding="utf-8", errors="replace")
        for m in QCLASS.finditer(text):
            rv.append((f.relative_to(root), m.group(1), m.group(2)))
    return rv


def classify(props):
    """Returns 'value-free', 'visitor', 'refused' or None (no private data) for the properties of a class."""
    has_arg = re.search(r"(^|;)\s*arg\s*=", props) is not None
    flags = re.search(r"(^|;)\s*flags\s*=\s*([^;\]]*)", props)
    value_free = bool(flags and "noQoreValues" in [x.strip() for x in flags.group(2).split(",")])
    visitor = re.search(r"(^|;)\s*values_visitor\s*=", props) is not None
    registrable = bool(flags and "registrable" in [x.strip() for x in flags.group(2).split(",")])
    if not has_arg:
        return "rule without private data" if (value_free or visitor or registrable) else None
    if registrable and not visitor:
        return "registrable without visitor"
    if visitor:
        # a visitor makes the private data readable for the checks of code that no sandbox governs; only the flag
        # "registrable" lets governed code register the objects of the class (qore#6948)
        return "visitor" if registrable else "check-only visitor"
    if value_free:
        return "value-free"
    return "refused"


class PrivateDataRulesTest(unittest.TestCase):
    def test_every_class_has_a_rule_or_a_reason(self):
        classes = qpp_classes(ROOT)
        self.assertTrue(classes, "no qpp class declarations found")
        report = {}
        for f, name, props in classes:
            kind = classify(props)
            if kind:
                report.setdefault(kind, []).append("%s (%s)" % (name, f))
        # a rule must belong to a class with private data
        self.assertNotIn("rule without private data", report, report.get("rule without private data"))
        self.assertNotIn("registrable without visitor", report, report.get("registrable without visitor"))
        # the classes whose rules are known
        names = {kind: {x.split(" ")[0] for x in v} for kind, v in report.items()}
        self.assertIn("Queue", names.get("visitor", set()))
        self.assertIn("Mutex", names.get("value-free", set()))
        self.assertIn("ThreadPool", names.get("check-only visitor", set()))
        known = [c for v in CLASSES_WITHOUT_RULE.values() for c in v.split()]
        self.assertEqual(len(set(known)), len(known), "a class is named twice")
        self.assertEqual(sorted(known), sorted(names.get("refused", set())),
                         "a class with private data needs the flag noQoreValues or a values_visitor "
                         "(design/module-sandboxing-audit-guide.md), or was given one and must leave the list")

    def test_http_client_classes(self):
        """The classes that every object with an HTTP client reaches have their rules (qore#9868)."""
        kinds = {name: classify(props) for f, name, props in qpp_classes(ROOT)}
        for name in ("EventNotifier", "HttpClientConnectionManagerBase"):
            self.assertEqual("value-free", kinds.get(name), name)
        for name in ("AbstractConnectionPool", "AbstractHttpPollConnection", "HttpClientConnectionBase",
                     "Http1ClientPollOperationBase", "Http2ClientPollOperationBase", "Http3ClientPollOperationBase",
                     "HttpClientPingPollOperationBase", "WebSocketClientPollOperationBase"):
            self.assertEqual("check-only visitor", kinds.get(name), name)

    def test_poll_operations(self):
        """Every poll operation class with private data has the rule of qore_poll_operation_check_values()."""
        without_rule = set()
        with_rule = set()
        for f, name, props in qpp_classes(ROOT):
            if f.parts[0] != "lib" or not re.search(r"PollOperation(Base)?$|^PollPipeline$", name):
                continue
            kind = classify(props)
            if kind in (None, "value-free"):
                continue
            if kind == "refused":
                without_rule.add(name)
                continue
            # not registrable: the methods of the operations store values without the check of a registered object
            self.assertEqual("check-only visitor", kind, name)
            self.assertRegex(props, POLL_OPERATION_VISITOR, name)
            with_rule.add(name)
        self.assertIn("SocketPollOperation", with_rule)
        self.assertEqual(POLL_OPERATIONS_WITHOUT_RULE, without_rule,
                         "a poll operation class needs values_visitor=qore_poll_operation_check_values "
                         "(design/module-sandboxing-audit-guide.md), or was given one and must leave the list")


if __name__ == "__main__":
    unittest.main()
