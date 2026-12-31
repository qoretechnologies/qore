#!/usr/bin/env python3
"""The methods of the check-only builtin classes check and mark what they store (qore#6948).

An object of a builtin class whose private data a values visitor reads (values_visitor=...) can be accepted by a
process-wide registration with the graph of the values that it holds; a class without the registrable flag gives no
check to its methods by itself.  A method of such a class that stores a value in the private data of its object (an
event queue, a callback, an argument, a result) must check the change and mark the value with the one helper of the
registered-object rule (QoreRegisteredStore, qore_registered_object_store() or a class wrapper of them): otherwise
code that a sandbox governs can store its code or objects in an object that the host registered, and the host can store
code of a sandboxed Program there, which every user of the registry then runs.

These tests read every qclass of lib/*.qpp and of the binary modules (modules/*/src/*.qpp) that has a values visitor
and neither the registrable nor the immutable flag, and every instance method of the class, and fail for each one whose
body calls none of the helpers and that registered-store-setters.txt next to this file does not list, and for each
entry of the list that no longer names such a method.  A method whose parameters hold only plain data (strings,
numbers, dates, binary data, booleans) or that has none is not exempt: it can attach code by name (an import of a
function into a Program, the commit of pending code), so it is listed too, by itself, or by a class entry for a class
whose methods name no code (the category class: not for the classes of CODE_BY_NAME, whose every method is listed or checks).
The list gives each entry a category:

    transient     the value is used during the call and not kept in the object (ex: data sent, a query's arguments)
    returned      the value is kept only in a new object that the method returns, not in this one
    gated         the class refuses code that a sandbox governs for the method (it may not use the object at all),
                  and the host cannot store code of a sandboxed Program (the reason says how)
    no-values     the class's private data holds no Qore values (its visitor returns none)
    reads         the method returns information and stores nothing
    uses          the method runs or uses what the object holds (its code, its threads) and stores nothing in it
    removes       the method removes or releases what the object holds and stores nothing new
    members       the method keeps the value in a member of the object, or removes it from one, with
                  QoreObject::setMemberValue(), which checks and marks what a registered object gets as the write of a
                  member by Qore code does, and it changes its other state only after a write that was not refused
                  (the test only finds a setMemberValue() call in the body: that the call stores the value, and the order,
                  are for the reviewer of the entry)
    open          the method stores or removes a value without the check: a known gap, whose reason starts with the
                  issue that closes it (qore#<number>)
    plain         the method stores only plain scalar data (an option, a path, a limit), which names no code
    class         (class <path> <Class> - <reason>) every method of the class whose parameters hold only plain data
                  or that has none stores no code and attaches none by name

The writers of a check-only class that are not methods of a Qore class (C++ code of the library or of a module that
changes the private data in the background) cannot be found by reading signatures: there is no Qore signature, and the
C++ code reaches the private data through the class's own C++ API.  For such a class the rule is kept in the class's
state itself, so that every writer goes through one checked store: the shared state of a Promise and its Future
(qore_future_private) stores a value only in its checked paths (setGuarded(), which storeChecked() and the Promise
methods use, and setException(), which checks the exception's argument), against the Promise and Future objects that
it records for itself; test_future_state_writers_are_checked() fails for a store of a value anywhere else (qore#6948).

The objects of the debugging API (ProgramControl, Breakpoint, DebugProgram) are not the Program object that a
registration may have accepted, so the rule cannot run for them; each of their instance methods that changes a Program
or one of its threads instead checks every Program that it changes for the caller (qore_program_control_check_change(),
which check_breakpoint_change() and qore_debug_program_private::checkProgramChange() call), or is listed in
DEBUGGER_READS below with the reason that it changes none; a method that takes a Breakpoint also checks the Program that
the breakpoint is assigned to, which it unassigns it from (DebuggerChangeCheckTest, qore#6948).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIB = ROOT / "lib"
LIST = Path(__file__).resolve().parent / "registered-store-setters.txt"

CATEGORIES = {"transient", "returned", "gated", "no-values", "reads", "uses", "removes", "plain", "open",
              "members"}

#! the classes whose methods can attach code to the object by a name (a function, a class, a module), so that a method
#! with only plain data or no parameters may store code: each of their methods checks or is listed by itself
CODE_BY_NAME = {"Program", "Expression"}

#! a method that may remove a value that the object holds (a queue, a callback, an observer): a class entry does not
#! cover it, as code that a sandbox governs removes nothing from a registered object; it checks, or is listed by itself
REMOVAL_NAME = re.compile(r"::(clear|remove|deregister|unregister|unset|delete)\w*\(")

#! the helpers of the rule
HELPER = re.compile(r"\bQoreRegistered(?:Store|Attach)\b|\bqore_registered_object_store(_args)?\s*\(|\bpromise_store\s*\(|"
                    r"\bqore_check_registered_object_change\s*\(|\bQoreStoredValueCheck\b")

#! the pinned form of the rule: the object is pinned from the check to the end of the store, so that a registration
#! that accepts it meanwhile waits for the store (QoreRegisteredStore, QoreRegisteredAttach); a bare call of
#! qore_registered_object_store() checks once and pins nothing (qore#6948)
PINNED = re.compile(r"\bQoreRegistered(?:Store|Attach)\s+\w+\s*\(")
UNPINNED = re.compile(r"\bqore_registered_object_store(?:_args)?\s*\(")

#! the parameter types that hold only plain scalar data
SCALAR = {"int", "softint", "bool", "softbool", "string", "softstring", "float", "softfloat", "number", "softnumber",
          "date", "softdate", "timeout", "binary", "data", "nothing"}

QCLASS = re.compile(r"^qclass\s+(\w+)(?:<[^>]*>)?\s*\[(.*?)\];", re.S | re.M)
# a method definition: an optional return type on the same line, then Class::name(params) [attrs] {; the parameters
# hold no parentheses, braces, comments or documentation commands, so that no doc comment is read as one
METHOD = re.compile(r"^(?!static\b)(?:[\w*<>:\[\],]+(?:[ \t]+[\w*<>:\[\],]+)*[ \t]+)?(\w+)::(\w+)\(([^(){};@/]*)\)"
                    r"\s*(?:\[[^\]]*\])?\s*\{", re.M)


def param_types(params):
    """Returns the types of the parameters of a qpp signature"""
    rv = []
    depth = 0
    cur = ""
    for c in params:
        if c in "<[(":
            depth += 1
        elif c in ">])":
            depth -= 1
        if c == "," and depth == 0:
            rv.append(cur)
            cur = ""
        else:
            cur += c
    if cur.strip():
        rv.append(cur)
    types = []
    for p in rv:
        p = p.split("=")[0].strip()
        if not p or p == "...":
            continue
        # the type is all but the last word (the name)
        t = p.rsplit(None, 1)[0] if len(p.split()) > 1 else p
        types.append(" ".join(t.split()))
    return types


def is_scalar(t):
    t = t.lstrip("*")
    base = re.sub(r"<.*", "", t)
    if base == "list":
        # a list of scalars only
        m = re.match(r"list<(\w+)>$", t)
        return bool(m and m.group(1) in SCALAR)
    if base in ("enum", "reference"):
        # an enum is a number; a reference is an output parameter, which the method writes and never keeps
        return True
    return base in SCALAR


def qpp_sources():
    """Returns the qpp sources of the library and of the binary modules"""
    return sorted(LIB.glob("*.qpp")) + sorted(ROOT.glob("modules/*/src/*.qpp"))


def check_only_classes():
    """Returns {class: path} for the qclasses with a values visitor and neither the registrable nor the immutable flag
    (the private data of an immutable class does not change after its constructor)"""
    rv = {}
    for path in qpp_sources():
        text = path.read_text(encoding="utf-8")
        for m in QCLASS.finditer(text):
            attrs = m.group(2)
            if "values_visitor=" not in attrs or "registrable" in attrs or re.search(r"\bimmutable\b", attrs):
                continue
            rv[m.group(1)] = path
    return rv


def body_of(text, start):
    """Returns the body of the method whose opening brace is just before \a start"""
    depth = 1
    i = start
    while depth and i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
        i += 1
    return text[start:i]


def storing_methods():
    """Returns {(path, Class::method(types)): (body, scalar)} for the methods that the rule covers; \a scalar is True if
    the parameters hold only plain data or there are none"""
    rv = {}
    for cls, path in check_only_classes().items():
        text = path.read_text(encoding="utf-8")
        for m in METHOD.finditer(text):
            if m.group(1) != cls:
                continue
            name = m.group(2)
            if name in ("constructor", "destructor", "copy"):
                continue
            types = param_types(m.group(3))
            # a C++ helper of the class in the same file, not a method of the Qore class
            if any("ExceptionSink" in t or "&" in t for t in types):
                continue
            key = (str(path.relative_to(ROOT)), "%s::%s(%s)" % (cls, name, ", ".join(types)))
            rv[key] = (body_of(text, m.end()), all(is_scalar(t) for t in types))
    return rv


def read_list():
    """Returns ({(path, signature): (category, reason)}, {(path, class): reason}) for the method and class entries"""
    rv = {}
    classes = {}
    for line in LIST.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cat, path, rest = line.split(" ", 2)
        sig, reason = rest.split(" - ", 1)
        if cat == "class":
            classes[(path, sig.strip())] = reason.strip()
        else:
            rv[(path, sig.strip())] = (cat, reason.strip())
    return rv, classes


def class_exempt(key, scalar, classes):
    """Returns True if a class entry covers the method \a key"""
    path, sig = key
    cls = sig.split("::", 1)[0]
    return scalar and cls not in CODE_BY_NAME and (path, cls) in classes and not REMOVAL_NAME.search(sig)


class RegisteredStoreSetterTest(unittest.TestCase):
    def test_classes_found(self):
        classes = check_only_classes()
        # the classes whose setters were the first cases (qore#6948)
        for cls in ("Datasource", "DatasourcePool", "Socket", "HTTPClient", "FtpClient", "Program", "ThreadPool",
                    "Promise", "FutureImpl"):
            self.assertIn(cls, classes)

    def test_methods_check_or_are_listed(self):
        listed, classes = read_list()
        missing = []
        for key, (body, scalar) in sorted(storing_methods().items()):
            if HELPER.search(body) or key in listed or class_exempt(key, scalar, classes):
                continue
            missing.append("%s %s" % key)
        self.assertEqual(missing, [], "methods of check-only classes that store a value with no registered-object "
                         "check (call QoreRegisteredStore or list them with a reason in %s)" % LIST.name)

    def test_member_entries_write_members(self):
        """a method listed for its member writes makes them itself or with a function of its file"""
        methods = storing_methods()
        bad = []
        for key, (cat, reason) in read_list()[0].items():
            if cat != "members" or key not in methods:
                continue
            text = (ROOT / key[0]).read_text(encoding="utf-8")
            body = methods[key][0]
            writers = set(re.findall(r"^static [^;{]*?\b(\w+)\([^;{]*\{(?=(?:(?!^\}).)*?setMemberValue\()", text, re.S | re.M))
            if "setMemberValue(" not in body and not any(re.search(r"\b%s\(" % w, body) for w in writers):
                bad.append("%s %s" % key)
        self.assertEqual(bad, [], "entries of the category members whose method writes no member")

    def test_open_entries_name_an_issue(self):
        """an open entry is a known gap: its reason starts with the issue that closes it"""
        bad = [line for line in LIST.read_text(encoding="utf-8").splitlines()
               if line.startswith("open ") and not re.search(r" - qore#\d+: \S", line)]
        self.assertEqual(bad, [], "open entries without an issue number")

    def test_list_entries_exist(self):
        methods = storing_methods()
        listed, classes = read_list()
        stale = []
        for key, (cat, reason) in sorted(listed.items()):
            self.assertIn(cat, CATEGORIES, "%s: unknown category %r" % (key, cat))
            self.assertTrue(reason, "%s: no reason" % (key,))
            if key not in methods:
                stale.append("%s %s" % key)
            elif HELPER.search(methods[key][0]):
                stale.append("%s %s (checks itself)" % key)
        only = check_only_classes()
        for (path, cls), reason in sorted(classes.items()):
            self.assertTrue(reason, "%s %s: no reason" % (path, cls))
            if cls in CODE_BY_NAME:
                stale.append("class %s %s (its methods are listed one by one)" % (path, cls))
            elif cls not in only or str(only[cls].relative_to(ROOT)) != path:
                stale.append("class %s %s (not a check-only class there)" % (path, cls))
            elif not any(k[0] == path and k[1].startswith(cls + "::") and scalar and not HELPER.search(body)
                         and k not in listed for k, (body, scalar) in methods.items()):
                stale.append("class %s %s (covers no method)" % (path, cls))
        self.assertEqual(stale, [], "entries of %s that name no unchecked method" % LIST.name)

    def test_attach_by_name_is_checked(self):
        # the methods that attach code to a Program by name (qore#6948): never listed, always checked
        methods = storing_methods()
        for name in ("importFunction", "importGlobalVariable", "importClass", "importHashDecl", "parse",
                     "parsePending", "parseCommit", "loadModule", "loadModuleWarn", "loadUserModuleWithProgram",
                     "loadUserModuleWithProgramWarn", "loadApplyToUserModule", "loadApplyToUserModuleWarn",
                     "loadApplyToPrivateUserModule", "loadApplyToPrivateUserModuleWarn", "importSystemClasses",
                     "importSystemHashDecls", "importSystemConstants", "importSystemFunctions", "importSystemApi",
                     "issueModuleCmd"):
            found = [k for k in methods if k[1].startswith("Program::%s(" % name)]
            self.assertTrue(found, "Program::%s() not found" % name)
            for k in found:
                self.assertRegex(methods[k][0], PINNED, "%s %s makes no pinned registered-object check" % k)

    def test_code_by_name_checks_are_pinned(self):
        # a method of a class whose methods attach code by name checks with the pinned form: a registration that
        # accepted the object between a bare check and the attach would not see what was attached, and the walk does
        # not read code attached by name (qore#6948)
        bare = []
        for key, (body, scalar) in sorted(storing_methods().items()):
            if key[1].split("::", 1)[0] in CODE_BY_NAME and UNPINNED.search(body):
                bare.append("%s %s" % key)
        self.assertEqual(bare, [], "methods that check with a bare qore_registered_object_store() call instead of "
                         "QoreRegisteredStore or QoreRegisteredAttach")


#! the functions of qore_future_private that may store a value in the state: the checked paths
FUTURE_CHECKED_STORES = {"setGuarded", "setException"}
#! a store of a value in the state of a Promise and its Future
FUTURE_STORE = re.compile(r"\b(result|err_arg)\s*=(?!=)")
#! the start of a function: a definition of the class in the source (at the start of the line), or an inline member
#! in the header
FUNC_START = re.compile(r"^(?:[\w<>*&]+[ \t]+)*qore_future_private::(~?\w+)\s*\(|^[ \t]+DLLLOCAL\b[^(;]*?\b(~?\w+)\s*\(")


def future_state_stores():
    """Returns [(path, line number, function)] for each store of a value in qore_future_private's state"""
    rv = []
    for rel in ("include/qore/intern/QoreFuture.h", "lib/QoreFuture.cpp"):
        func = None
        for n, line in enumerate((ROOT / rel).read_text(encoding="utf-8").splitlines(), 1):
            stripped = line.strip()
            if stripped.startswith(("//", "/*", "*")):
                continue
            m = FUNC_START.match(line)
            if m:
                func = m.group(1) or m.group(2)
            if FUTURE_STORE.search(line):
                rv.append((rel, n, func))
    return rv


class FutureStateWriterTest(unittest.TestCase):
    def test_future_state_writers_are_checked(self):
        stores = future_state_stores()
        # the checked paths store the result and the argument of a rejection
        self.assertTrue(stores, "no store of the state of a Promise and its Future was found")
        self.assertEqual({f for (_, _, f) in stores}, FUTURE_CHECKED_STORES,
                         "the state of a Promise and its Future stores a value outside its checked paths "
                         "(setGuarded(), setException()): %s" % stores)

    def test_future_setters_use_the_checked_store(self):
        text = (ROOT / "include/qore/intern/QoreFuture.h").read_text(encoding="utf-8")
        for name in ("set(QoreValue val, ExceptionSink* xsink)",
                     "setError(const char* err, const char* desc, QoreValue arg, bool host_origin, "
                     "ExceptionSink* xsink)"):
            i = text.find("DLLLOCAL void " + name)
            self.assertGreaterEqual(i, 0, name)
            body = text[i:text.find("}", i)]
            self.assertIn("storeChecked(", body, "qore_future_private::%s must store through storeChecked()" % name)
        # every Future object of the library records itself as a guard of its state
        impl = (LIB / "QC_FutureImpl.qpp").read_text(encoding="utf-8")
        self.assertRegex(impl, r"getFromFuture\(future\)->setFutureObject\(\*rv\)")


#! the qpp sources of the debugging API and their classes
DEBUGGER_SOURCES = {"ProgramControl": "QC_ProgramControl.qpp", "Breakpoint": "QC_Breakpoint.qpp",
                    "DebugProgram": "QC_DebugProgram.qpp"}

#! the checks of a change of a Program through the debugging API
DEBUGGER_CHANGE_CHECK = re.compile(r"\bqore_program_control_check_change\s*\(|\bcheck_breakpoint_change\s*\(|"
                                   r"\bcheckProgramChange\s*\(")

#! the check of the Program that a breakpoint is assigned to (check_breakpoint_change() of the breakpoint itself, or
#! a check of the Program that qore_breakpoint_ops::getReferencedProgram() returns)
BREAKPOINT_PROGRAM_CHECK = re.compile(r"\bcheck_breakpoint_change\s*\(|\bgetReferencedProgram\s*\(")

#! the instance methods of the debugging API that change no Program and no thread, with the reason
DEBUGGER_READS = {
    "ProgramControl::createEvalProgram": "copies the Program into a new one, which it returns",
    "ProgramControl::getParseOptions": "reads",
    "ProgramControl::getScriptDir": "reads",
    "ProgramControl::getScriptName": "reads",
    "ProgramControl::getScriptPath": "reads",
    "ProgramControl::getTimeZone": "reads",
    "ProgramControl::isDefined": "reads",
    "ProgramControl::getDefine": "reads",
    "ProgramControl::getAllDefines": "reads",
    "ProgramControl::getProgramId": "only identifies the Program",
    "ProgramControl::getThreadList": "reads",
    "ProgramControl::existsFunction": "reads",
    "ProgramControl::getGlobalVariable": "reads",
    "ProgramControl::getGlobalVars": "reads",
    "ProgramControl::getBreakpoints": "reads (returns new Breakpoint objects, whose changes check)",
    "ProgramControl::getTopLevelLocalVars": "reads",
    "ProgramControl::getStatementIdInfo": "reads",
    "ProgramControl::getStatementIds": "reads",
    "ProgramControl::findStatementId": "reads",
    "ProgramControl::findStatementIds": "reads",
    "ProgramControl::getStepInTargets": "reads",
    "ProgramControl::findFunctionStatementId": "reads",
    "ProgramControl::findFunctionVariants": "reads",
    "ProgramControl::getSourceLabels": "reads",
    "ProgramControl::getSourceFileNames": "reads",
    "Breakpoint::getEnabled": "reads",
    "Breakpoint::getPolicy": "reads",
    "Breakpoint::getProgram": "reads (returns a new ProgramControl object, whose changes check)",
    "Breakpoint::getStatementIds": "reads",
    "Breakpoint::getThreadIds": "reads",
    "Breakpoint::isThreadId": "reads",
    "Breakpoint::getBreakpointId": "only identifies the breakpoint",
    "DebugProgram::getInterruptedCount": "reads",
    "DebugProgram::getAllPrograms": "reads",
    "DebugProgram::checkDataBreakpoint": "reads",
    "DebugProgram::getDataBreakpoints": "reads",
    "DebugProgram::getJumpTargets": "reads",
    "DebugProgram::onDataBreakpoint": "an event handler of the debugger, which a subclass overrides; changes nothing",
    "DebugProgram::onDataBreakpointExpired": "an event handler of the debugger; changes nothing",
    "DebugProgram::onDataBreakpointForeignChange": "an event handler of the debugger; changes nothing",
    "DebugProgram::onRunExit": "an event handler of the debugger; changes nothing",
    "DebugProgram::onWarning": "an event handler of the debugger; changes nothing",
}


def debugger_methods():
    """Returns {Class::method: (params, body)} for the instance methods of the classes of the debugging API"""
    rv = {}
    for cls, src in DEBUGGER_SOURCES.items():
        text = (LIB / src).read_text(encoding="utf-8")
        for m in METHOD.finditer(text):
            if m.group(1) != cls or m.group(2) in ("constructor", "destructor", "copy"):
                continue
            rv["%s::%s" % (cls, m.group(2))] = (m.group(3), body_of(text, m.end()))
    return rv


class DebuggerChangeCheckTest(unittest.TestCase):
    def test_methods_found(self):
        methods = debugger_methods()
        for name in ("ProgramControl::assignBreakpoint", "ProgramControl::cancelThread", "Breakpoint::assignProgram",
                     "DebugProgram::addProgram", "DebugProgram::waitForTerminationAndClear"):
            self.assertIn(name, methods)

    def test_changes_are_checked(self):
        missing = []
        for name, (params, body) in sorted(debugger_methods().items()):
            if name not in DEBUGGER_READS and not DEBUGGER_CHANGE_CHECK.search(body):
                missing.append(name)
        self.assertEqual(missing, [], "methods of the debugging API that change a Program or a thread with no check "
                         "of the change for the caller (call qore_program_control_check_change() for each Program "
                         "that they change, or list them in DEBUGGER_READS with the reason that they change none)")

    def test_reads_are_not_stale(self):
        methods = debugger_methods()
        stale = []
        for name in sorted(DEBUGGER_READS):
            if name not in methods:
                stale.append(name + " (not found)")
            elif DEBUGGER_CHANGE_CHECK.search(methods[name][1]):
                stale.append(name + " (checks a change)")
        self.assertEqual(stale, [], "entries of DEBUGGER_READS that name no method that changes nothing")

    def test_breakpoint_program_is_checked(self):
        # a change that takes a Breakpoint unassigns it from the Program that it is assigned to, which is checked too
        # (ProgramControl::assignBreakpoint(), qore#6948)
        missing = []
        for name, (params, body) in sorted(debugger_methods().items()):
            if name in DEBUGGER_READS or not re.search(r"\bBreakpoint\b", params):
                continue
            if not BREAKPOINT_PROGRAM_CHECK.search(body):
                missing.append(name)
        self.assertTrue(any(re.search(r"\bBreakpoint\b", p) for n, (p, b) in debugger_methods().items()
                            if n not in DEBUGGER_READS), "no method of the debugging API takes a Breakpoint")
        self.assertEqual(missing, [], "methods of the debugging API that take a Breakpoint and do not check the "
                         "Program that it is assigned to")


if __name__ == "__main__":
    unittest.main()
