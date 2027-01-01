#!/usr/bin/env python3
"""Every object that builtin code creates is decided: created for the calling code, or for the receiver (qore#9565).

A builtin method runs with its receiver as the current object, so an object that it creates takes the receiver's
sandbox provenance and owner (qore_capture_sandbox_provenance(), qore_creator_is_sandbox_owner()): right for an object
that the receiver keeps for itself (qore#6842), wrong for one that it returns to its caller, which would then be
governed by the sandbox of the code that created the receiver and co-owned by it.  Such a creation is made with
qore_new_caller_object() or in a QoreReceiverCallerCreationScope (include/qore/intern/QoreSandboxProvenance.h), which
capture the calling code instead (qore#9040, qore#9565; see design/sandbox-provenance.md).  The binary modules cannot
use them yet: their sites are listed as pending (qore#9646).

These tests scan the C++ sources of the library and of the binary modules (include, lib, modules/*/src: .cpp, .h, .hpp,
.c, .mm and .qpp) for every creation of an object: ``new QoreObject(`` (also ``new (std::nothrow) QoreObject(`` and
``new ::QoreObject{``), ``qore_new_caller_object(``, a construction or copy through a class (``->execConstructor(``,
``execConstructorVariant``, ``execSystemConstructor``, ``execCopy``) and a call of a followed definition, which counts
as a creation of its caller: a definition listed as "helper" or "caller-scoped", and any other listed definition (except
a "scoped" or "process" one, and a builtin method, function or pseudo-method of a qpp file, which C++ code does not call
by its name) that returns what it creates (a creation in a return statement, a variable or holder assigned one and
returned or released in a return statement).  A call is matched by the callee's name: through an object of a declared
class only if the class is related to the callee's (the callee's class, a base or a derived class; an undeclared object
counts), qualified only with a related class, and bare only for a function or in a method of a related class.  The tests
fail for each definition with a creation that caller-creation-sites.txt next to this file does not list, for a listed
definition whose number of creations differs, for a line that the scan no longer finds, for a "scoped" definition
without a creation scope (QoreReceiverCallerCreationScope or qore_new_caller_object()), for a "scoped" definition whose
number of creations outside a creation scope differs from its line (a scope covers the creations after it to the end of
the block that declares it; each overload counts), for a creation scope in a definition that is not "scoped", for a
creation scope that covers no creation (except in a scoped definition listed with no creations), for a creation scope or
a qore_new_caller_object() with a null receiver, and for a line without its reason where its kind needs one. So each new
creation, and each new caller of a definition that hands one out, needs a decision. A line of the list is:

    <kind> <path> <definition> <count>[:<unscoped>] [# <reason>]

where <definition> is a function or Class::method (all overloads of a name are one definition), or "-" for the code of
the file outside any definition (the initializer of a constant), <count> is the number of creations in it (0 for a
scoped definition whose creations are made by a callee that the scan does not match, which its reason names), <unscoped>
the number of them outside a creation scope (only for a scoped definition, whose reason then says what they are; 0 when
it is left out), and <kind>:

    scoped       a non-static builtin method (or code that only such a method runs) that returns what it creates to its
                 caller, directly or in a returned container: the creation is in a creation scope; the definition may
                 also create objects that it keeps (its reason then says which)
    caller-scoped
                 a definition that creates an object for the caller of a builtin method that calls it, in the creation
                 scope of that method (its callers are followed); reason required
    internal     the object is the receiver's own (it keeps it, owned by itself, qore#6842), or is handed to an internal
                 component and never to the calling code; reason required
    internal-shared
                 the receiver keeps the object and also hands it out: it keeps the receiver's provenance, which the
                 reference documentation of the method notes; reason required
    no-receiver  a builtin function, a static method, a pseudo-method (a pseudo-method call does not make its value
                 the current object), a constructor (its receiver is the new object), or an engine path (construction,
                 copy, deserialization): the current object is the calling code's
    other-thread the creation runs on another thread (an I/O controller thread), where no receiver method of the
                 calling code is on the stack; reason required
    process      a process-wide object (a singleton); reason required
    helper       a definition that creates the object for its callers, which are followed: each call of it counts as one
                 creation of its caller; reason required
    pending      a creation that returns an object to the caller that this change does not attribute to it yet; the
                 reason names the issue: qore#9646 (the binary modules, which need a public creation scope) or
                 qore#9647 (an object created on another thread or by a constructor that runs Qore code)

The scan reads code with the light parser of test_process_wide_registry_inventory.py (comments and the contents of
strings are skipped); it matches helpers by name.

Each scoped definition also has a "state" line, which says what the object that it returns shares with an existing
object (the list explains the states): the tests fail for a scoped definition without one, for a call of
setSharedStateProvenance() in a definition whose state is not "shared-source" (and for one without the call whose state
is), for a "shared-held" definition that does not store its receiver as the member "sock" of each object that it
creates, or that creates a C++ operation that the rule of the poll operations (qore#9732) refuses, and for a
"shared-refused" definition that names a class that declares a value rule, unless the definition creates C++ operations
that the rule of the poll operations refuses, and the class has that rule or holds no values.  A class that is named
only to read the type of the receiver, as in qore_get_object_base_type(self, QC_CHANNEL), is not one that it creates.

The tests do not verify the other states: "own", "shared-plain" and "shared-checked" are accepted as they are written,
and "shared-refused" is compared only for a definition whose body names the class that it creates as QC_<class>.
Channel::iterator(), Program::getProgram() and DebugProgram::getAllPrograms() create the object through a helper and
name no class, so their lines are not compared with the code: a change of one of these definitions needs a review of
its line.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import importlib.util
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).resolve().parent / "caller-creation-sites.txt"

KINDS = {"scoped", "caller-scoped", "internal", "internal-shared", "no-receiver", "other-thread", "process", "helper",
         "pending"}
#! the kinds whose lines need a reason
REASON_KINDS = {"caller-scoped", "internal", "internal-shared", "other-thread", "process", "helper", "pending"}
#! what the object that a scoped definition returns shares with an existing object (the "state" lines of the list; see
#! there), and those that need a reason
STATES = {"own", "shared-source", "shared-checked", "shared-held", "shared-refused", "shared-plain"}
STATE_REASONS = STATES - {"own"}
#! gives a returned object the provenance of the object that it shares its state with
SET_SHARED = re.compile(r"(?:->|\.)\s*setSharedStateProvenance\s*\(")
#! an object that a definition creates for the caller, and the receiver as a member of an object; the first group is the
#! name of the object's variable, the second the member's name, which the scan blanks: its position is that in the text
CALLER_VARIABLE = re.compile(r"\b(\w+)\s*\(\s*qore_new_caller_object\s*\(")
HOLDS_RECEIVER = re.compile(r"\bqore_poll_op_set_member\s*\(\s*\*?(\w+)\s*,\s*\"([^\"]*)\"\s*,\s*"
                            r"self->objectRefSelf\s*\(\s*\)\s*,")
#! the type of the receiver, or a type argument of it, as an object of the class named: no object of it is created
RECEIVER_TYPE = re.compile(r"\bqore_get_object_base_type(?:_arg)?\s*\(\s*self\s*,\s*QC_\w+")
#! the value rule of the poll operation classes, which judges the C++ operation that an object holds (qore#9732), the
#! file that lists the operations that it accepts by their types, and the class that the other accepted ones derive from
POLL_VISITOR = "qore_poll_operation_check_values"
POLL_VALUES = "lib/QorePollOperationValues.cpp"
POLL_VALUES_CLASS = re.compile(r"\bclass\s+(?:DLLLOCAL\s+)?(\w+)\s+(?:final\s*)?:[^{;]*\bQorePollOperationValues\b"
                               r"[^{;]*\{")
#! the creation of a C++ poll operation
NEW_POLL_OPERATION = re.compile(r"\bnew\s+(\w*Poll\w*)\s*\(")
#! the issues that a pending line names
PENDING_ISSUES = ("qore#9646", "qore#9647")
SUFFIXES = {".cpp", ".h", ".hpp", ".c", ".mm", ".qpp"}
#! the file that defines the creation scope and qore_new_caller_object()
EXCLUDED = {"include/qore/intern/QoreSandboxProvenance.h"}
#! the creation of an object: unscoped (also with a placement or nothrow new, and a construction or a copy through a
#! class, which runs the constructor or the copy method of the class), and for the caller
NEW_OBJECT = re.compile(r"\bnew\s*(?:\([^)]*\)\s*)?(?:::\s*)?QoreObject\s*[({]|(?:->|\.)exec(?:Constructor(?:Variant"
                        r"|WithPolicy)?|SystemConstructor|Copy)\s*\(")
CALLER_OBJECT = re.compile(r"(?<![\w:])qore_new_caller_object\s*\(")
#! the declaration of a creation scope
SCOPE = re.compile(r"\bQoreReceiverCallerCreationScope\s+\w+\s*[({]")
#! a creation scope or a creation for the caller with a null receiver, which captures nothing of the caller
NULL_RECEIVER = re.compile(r"(?:\bQoreReceiverCallerCreationScope\s+\w+\s*[({]|(?<![\w:])qore_new_caller_object\s*\()"
                           r"\s*(?:nullptr|NULL|0)\s*[,)}]")
#! the name of the code of a file outside the definitions that the scan recognizes (a constant's initializer)
UNATTRIBUTED = "-"
#! the kinds whose definitions are not followed to their callers: a scoped definition creates in its own scope, and a
#! process-wide object is the process's, whoever calls the definition that hands it out
NOT_FOLLOWED = {"scoped", "process"}
#! the declaration of a variable, parameter or member of a class type, matched before its name: "Type* name",
#! "Type& name", "Holder<Type> name", "Type name" and the private data argument of a qpp class ("arg=Type* name"); the
#! character after the name must not start a call
DECLARATIONS = re.compile(r"(?:\b(\w+)\s*(?:const\s*)?(?:\*+|&)\s*(?:const\s+)?|<\s*(?:const\s+)?(\w+)\s*\*?\s*>\s*"
                          r"|\b(\w+)\s+)$")
#! the names of %Qore types that a builtin function of a qpp file returns, which are no C++ types
QORE_TYPES = {"nothing", "string", "auto", "any", "softint", "softfloat", "softbool", "softstring", "softdate",
              "softlist", "date", "float", "number", "binary", "list", "hash", "object", "code", "reference", "timeout",
              "data"}
NOT_TYPES = {"return", "const", "new", "delete", "auto", "else", "case", "goto", "throw", "typename", "struct", "class"}


def load_parser():
    spec = importlib.util.spec_from_file_location(
        "process_wide_registry_inventory", Path(__file__).with_name("test_process_wide_registry_inventory.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


PARSER = load_parser()


def sources():
    """Returns the files that the scan reads, as (relative path, path)."""
    tops = [ROOT / "include", ROOT / "lib"] + sorted((ROOT / "modules").glob("*/src"))
    for top in tops:
        for path in sorted(top.rglob("*")):
            rel = path.relative_to(ROOT).as_posix()
            if path.is_file() and path.suffix in SUFFIXES and rel not in EXCLUDED and "/test/" not in rel:
                yield rel, path


def read_list(text=None):
    """Returns ({(path, definition): (kind, count, reason, line number)}, [problems])."""
    if text is None:
        text = LIST.read_text(encoding="utf-8")
    rv = {}
    problems = []
    for n, line in enumerate(text.split("\n"), 1):
        body, _, reason = line.partition("#")
        fields = body.split()
        # the state lines are read by read_states()
        if not fields or fields[0] == "state":
            continue
        if len(fields) != 4:
            problems.append("line %d: expected <kind> <path> <definition> <count>: %r" % (n, line))
            continue
        kind, path, name, count = fields
        reason = reason.strip()
        if kind not in KINDS:
            problems.append("line %d: unknown kind %r" % (n, kind))
        if kind in REASON_KINDS and not reason:
            problems.append("line %d: %s %s needs a reason" % (n, kind, name))
        if kind == "pending" and not any(i in reason for i in PENDING_ISSUES):
            problems.append("line %d: pending %s must name %s" % (n, name, " or ".join(PENDING_ISSUES)))
        if name == "*":
            problems.append("line %d: \"*\" is not a definition: list each definition of the file" % n)
        count, colon, unscoped = count.partition(":")
        if colon and (kind != "scoped" or not unscoped.isdigit() or not reason):
            problems.append("line %d: only a scoped definition with a reason has a number of unscoped creations "
                            "(<count>:<unscoped>)" % n)
            unscoped = "0"
        unscoped = int(unscoped) if colon and unscoped.isdigit() else 0
        if name == "*":
            count = 0
        elif not count.isdigit() or (not int(count) and kind not in ("scoped", "helper")):
            problems.append("line %d: the count of %s must be a positive number" % (n, name))
            count = 0
        else:
            count = int(count)
            if unscoped > count:
                problems.append("line %d: %s has more unscoped creations than creations" % (n, name))
        if (path, name) in rv:
            problems.append("line %d: %s %s is listed twice" % (n, path, name))
        rv[(path, name)] = (kind, count, reason, n, unscoped)
    return rv, problems


def read_states(text=None):
    """Returns ({(path, definition): (state, line number)}, [problems]) of the state lines of the list."""
    if text is None:
        text = LIST.read_text(encoding="utf-8")
    rv = {}
    problems = []
    for n, line in enumerate(text.split("\n"), 1):
        body, _, reason = line.partition("#")
        fields = body.split()
        if not fields or fields[0] != "state":
            continue
        if len(fields) != 4 or fields[3] not in STATES:
            problems.append("line %d: expected state <path> <definition> <%s>: %r"
                            % (n, "|".join(sorted(STATES)), line))
            continue
        _, path, name, state = fields
        if state in STATE_REASONS and not reason.strip():
            problems.append("line %d: %s %s needs a reason" % (n, state, name))
        if (path, name) in rv:
            problems.append("line %d: the state of %s %s is listed twice" % (n, path, name))
        rv[(path, name)] = (state, n)
    return rv, problems


def value_rule_classes(files):
    """Returns the builtin classes whose definition declares a value rule: the names, in upper case, with the visitor
    of the rule ("" for a class whose private data holds no values)."""
    rv = {}
    for rel, (code, _) in files.items():
        if rel.endswith(".qpp"):
            for m in re.finditer(r"(?:^|[\s;])qclass\s+(\w+)\s*(?:<[^>\[]*>\s*)?\[([^\]]*)\]", code):
                visitor = re.search(r"\bvalues_visitor\s*=\s*(\w+)", m.group(2))
                if visitor or re.search(r"\bnoQoreValues\b", m.group(2)):
                    rv[m.group(1).upper()] = visitor.group(1) if visitor else ""
    return rv


def accepted_poll_operations(files):
    """Returns the C++ poll operations that the value rule of the poll operation classes does not refuse (qore#9732)."""
    rv = set()
    for rel, (code, _) in files.items():
        rv.update(POLL_VALUES_CLASS.findall(code))
        if rel == POLL_VALUES:
            rv.update(re.findall(r"\btypeid\s*\(\s*(\w+)\s*\)", code))
    return rv


def state_problems(listed, states, files, read=lambda rel: (ROOT / rel).read_text(encoding="utf-8", errors="replace")):
    """Returns the scoped definitions with no decision about the state that the returned object shares, the decisions
    of others, and those that the code does not match; read returns the text of a file."""
    rv = []
    scoped = {key for key, (kind, *_) in listed.items() if kind == "scoped"}
    for path, name in sorted(scoped - set(states)):
        rv.append("%s %s: no state line in %s: decide what the returned object shares with an existing one (qore#9565)"
                  % (path, name, LIST.name))
    for path, name in sorted(set(states) - scoped):
        rv.append("line %d: %s %s has a state but is not scoped" % (states[(path, name)][1], path, name))
    ruled = value_rule_classes(files)
    accepted = accepted_poll_operations(files)
    for rel, (code, defs) in files.items():
        for name in sorted({n for _, _, n in defs}):
            body = "\n".join(code[s:e] for s, e, n in defs if n == name)
            state = states.get((rel, name), ("",))[0]
            if bool(SET_SHARED.search(body)) != (state == "shared-source"):
                rv.append("%s %s: setSharedStateProvenance() is called for a returned object if and only if its state "
                          "is listed as shared-source" % (rel, name))
            ops = set(NEW_POLL_OPERATION.findall(body))
            if state == "shared-held":
                # by definition: overloads have the same name, and each creates its own object
                text = read(rel)
                for start, end in ((s, e) for s, e, n in defs if n == name):
                    created = CALLER_VARIABLE.findall(code, start, end)
                    held = [m.group(1) for m in HOLDS_RECEIVER.finditer(code, start, end)
                            if text[m.start(2):m.end(2)] == "sock"]
                    if (not created or len(created) != len(CALLER_OBJECT.findall(code, start, end))
                            or sorted(created) != sorted(held)):
                        rv.append("%s %s: a new object does not get self->objectRefSelf() as its member \"sock\": "
                                  "shared-held does not hold" % (rel, name))
                if not ops or ops - accepted:
                    rv.append("%s %s: the value rule refuses the operations that it creates (%s): shared-held does not "
                              "hold" % (rel, name, ", ".join(sorted(ops - accepted)) or "none found"))
            if state == "shared-refused":
                for cls in sorted(set(re.findall(r"\bQC_(\w+)", RECEIVER_TYPE.sub("", body))) & set(ruled)):
                    # an object of a class that holds no values (""), such as the EventNotifier of an operation, is
                    # accepted beside a refused operation, and shares no values
                    if ruled[cls] in (POLL_VISITOR, "") and ops and not ops & accepted:
                        continue
                    rv.append("%s %s: the class %s declares a value rule, so a registration can accept its objects: "
                              "shared-refused does not hold" % (rel, name, cls))
    return rv


def statement_before(code, pos):
    """Returns the code of the statement before pos (from the end of the previous statement or block)."""
    i = max(code.rfind(";", 0, pos), code.rfind("{", 0, pos), code.rfind("}", 0, pos))
    return code[i + 1:pos].lstrip()


def block_end(code, pos):
    """Returns the position of the end of the block that contains pos (its closing brace), or the end of the code."""
    depth = 0
    for i in range(pos, len(code)):
        c = code[i]
        if c == "{":
            depth += 1
        elif c == "}":
            if not depth:
                return i
            depth -= 1
    return len(code)


def returns_creation(body):
    """True if the code of a definition returns an object that it creates: a creation in a return statement, or a
    holder of one that it releases in a return statement."""
    for m in list(NEW_OBJECT.finditer(body)) + list(CALLER_OBJECT.finditer(body)):
        before = statement_before(body, m.start())
        if before.startswith("return"):
            return True
        # "rv = new QoreObject(...); ... return rv;" (also a declaration "QoreObject* rv = ...", and a holder
        # constructed with it: "Holder rv(new QoreObject(...))" released or returned)
        v = re.search(r"\b(\w+)\s*(?:=|\(|\{)\s*$", before)
        if v and re.search(r"\breturn\s+%s\s*(?:;|(?:\.|->)\s*release\s*\(\s*\)\s*;)" % re.escape(v.group(1)),
                           body[m.end():]):
            return True
    return bool(re.search(r"\breturn\s+\w+\s*(?:\.|->)\s*release\s*\(\s*\)", body) and NEW_OBJECT.search(body))


def qpp_classes(code):
    """Returns the builtin classes that a qpp file defines."""
    return set(re.findall(r"(?:^|[\s;])qclass\s+(\w+)", code))


def related(a, b):
    """True if one of the classes is the other or inherits it (a call through a base class can reach an override)."""
    return a == b or PARSER.inherits(a, {b}) or PARSER.inherits(b, {a})


class Scanner:
    """Scans files for creations; the callers of the definitions that create the objects that they return (and of the
    helpers and caller-scoped definitions) are followed: each call counts as a creation of its caller.

    A call is matched by the last name component of the callee: a call through an object (obj->name(), obj.name())
    counts when the declared class of obj (found in the definition, then in the file, then in every file read) is the
    callee's class, a base class or a derived class of it, or when no declaration is found (also a call through another
    expression, such as "(*it)->name()"); a call of a qualified name
    (Class::name()) when its class is related so; a bare call when the callee is a function, or when the caller is a
    method of a related class.
    """

    def __init__(self, files, listed):
        #! {rel: (code, defs)}
        self.files = files
        self.listed = listed
        self.qclasses = {rel: qpp_classes(code) for rel, (code, _) in files.items() if rel.endswith(".qpp")}
        self.followed = {}
        for (path, name), (kind, *_) in listed.items():
            if name == "*" or kind in NOT_FOLLOWED or path not in files or self.isBuiltin(path, name):
                continue
            if kind in ("helper", "caller-scoped") or self.definitionReturnsCreation(path, name):
                cls = name.split("::")[-2] if "::" in name else None
                self.followed.setdefault(name.split("::")[-1], []).append((path, name, cls))
        names = sorted(self.followed, key=len, reverse=True)
        self.pattern = re.compile(r"(?<![\w~])(%s)\s*\(" % "|".join(re.escape(n) for n in names)) if names else None
        self._types = {}

    def isBuiltin(self, path, name):
        """True for a builtin method, function or pseudo-method of a qpp file, which C++ code does not call by its name:
        a method of a class that the file defines, or a function with a flags block ("[...]") after its parameters or
        a %Qore return type (one that starts with "*" or has type arguments, or a %Qore name of a type)."""
        if not path.endswith(".qpp"):
            return False
        if "::" in name:
            return name.split("::")[0] in self.qclasses.get(path, ())
        code, defs = self.files[path]
        for start, _, n in defs:
            if n != name:
                continue
            i = max(code.rfind("}", 0, start), code.rfind("{", 0, start))
            header = code[i + 1:start].strip()
            if re.search(r"\)\s*(?:const\s*)?\[[^\[\]]*\]$", header):
                return True
            header = header.split(";")[-1].strip()
            m = re.match(r"(?:(?:static|DLLLOCAL|DLLEXPORT|inline)\s+)*(\S+)\s+%s\s*\(" % re.escape(name), header)
            return bool(m) and (m.group(1).startswith("*") or "<" in m.group(1) or m.group(1) in QORE_TYPES)
        return False

    def definitionReturnsCreation(self, path, name):
        code, defs = self.files[path]
        return any(returns_creation(code[s:e]) for s, e, n in defs if n == name)

    def declaredTypes(self, var, texts):
        """Returns the classes that var is declared with in the first of the texts that declares it, or None."""
        name = re.compile(r"\b%s\b(?!\s*\()" % re.escape(var))
        for text in texts:
            found = set()
            for m in name.finditer(text):
                d = DECLARATIONS.search(text, max(0, m.start() - 120), m.start())
                if d:
                    t = d.group(1) or d.group(2) or d.group(3)
                    g = 1 if d.group(1) else 2 if d.group(2) else 3
                    # a word of a preprocessor directive ("#ifdef DEBUG" before the next line) is no type
                    line = text[text.rfind("\n", 0, d.start(g)) + 1:d.start(g)]
                    if t not in NOT_TYPES and not line.lstrip().startswith("#"):
                        found.add(t)
            if found:
                return found
        return None

    def globalTypes(self, var):
        if var not in self._types:
            found = set()
            for code, _ in self.files.values():
                if var in code:
                    found |= self.declaredTypes(var, (code,)) or set()
            self._types[var] = found or None
        return self._types[var]

    def callCounts(self, code, pos, caller, body, callees):
        """True if the call at pos (in the definition caller, whose code is body) can call one of the callees."""
        pre = code[max(0, pos - 200):pos]
        classes = {cls for _, _, cls in callees if cls}
        function = any(cls is None for _, _, cls in callees)
        member = re.search(r"(\w+)\s*(?:\(\s*\))?\s*(?:->|\.)\s*$", pre)
        if member:
            if not classes:
                return False
            types = self.declaredTypes(member.group(1), (body, code)) or self.globalTypes(member.group(1))
            return not types or any(related(t, c) for t in types for c in classes)
        if re.search(r"(?:->|\.)\s*$", pre):
            # a call through an expression whose class is not found ("(*it)->name()", "v[i].name()"): it counts
            return bool(classes)
        qual = re.search(r"(\w+)\s*::\s*$", pre)
        if qual:
            return function and not classes or any(related(qual.group(1), c) for c in classes)
        if function:
            return True
        cls = caller.split("::")[-2] if "::" in caller else None
        return bool(cls) and any(related(cls, c) for c in classes)

    def scanText(self, rel, code, defs):
        """Returns ({(path, definition): count}, {(path, definition): scopes}, {(path, definition): unscoped},
        [((path, definition), issue)]) for the code of one file: unscoped counts the creations of each definition that
        no creation scope covers (a creation for the caller is covered by itself), and the issues are the creation
        scopes that cover no creation and those with a null receiver."""
        creations = {}
        scopes = {}
        unscoped = {}
        issues = []
        new_sites = [(m.start(), m.end()) for m in NEW_OBJECT.finditer(code)]
        sites = [s for s, _ in new_sites]
        scoped_sites = [m.start() for m in CALLER_OBJECT.finditer(code)]
        sites += scoped_sites
        matched = {s for s in scoped_sites} | {k for s, e in new_sites for k in range(s, e)}

        def around(pos):
            inner = [d for d in defs if d[0] < pos < d[1]]
            return max(inner, key=lambda d: d[0]) if inner else None

        if self.pattern:
            for m in self.pattern.finditer(code):
                d = around(m.start())
                # a declaration, the definition of the callee itself (a recursive call creates nothing more), or a
                # creation that is counted already (->execConstructor())
                if not d or m.start() in matched:
                    continue
                callees = [c for c in self.followed[m.group(1)] if not (c[0] == rel and c[1] == d[2])]
                if callees and self.callCounts(code, m.start(), d[2], code[d[0]:d[1]], callees):
                    sites.append(m.start())
        # a creation scope lives to the end of the block that declares it
        scope_ranges = [(m.start(), block_end(code, m.end())) for m in SCOPE.finditer(code)]
        null = {m.start() for m in NULL_RECEIVER.finditer(code)}
        for pos in sites:
            d = around(pos)
            key = (rel, d[2] if d else UNATTRIBUTED)
            creations[key] = creations.get(key, 0) + 1
            covered = pos not in null and (pos in scoped_sites
                                           or any(s < pos < e for s, e in scope_ranges if s not in null))
            if not covered:
                unscoped[key] = unscoped.get(key, 0) + 1
        for s, e in scope_ranges:
            d = around(s)
            name = d[2] if d else UNATTRIBUTED
            if s in null:
                issues.append(((rel, name), "a creation scope with a null receiver"))
            elif not any(s < pos < e for pos in sites):
                issues.append(((rel, name), "a creation scope that covers no creation"))
        for pos in scoped_sites:
            if pos in null:
                d = around(pos)
                issues.append(((rel, d[2] if d else UNATTRIBUTED), "qore_new_caller_object() with a null receiver"))
        for pos in [m.start() for m in SCOPE.finditer(code)] + scoped_sites:
            d = around(pos)
            key = (rel, d[2] if d else UNATTRIBUTED)
            scopes[key] = scopes.get(key, 0) + 1
        return creations, scopes, unscoped, issues


def scan_text(rel, code, defs, listed):
    """Scans the code of one file alone (for tests): returns the results of Scanner.scanText()."""
    return Scanner({rel: (code, defs)}, listed).scanText(rel, code, defs)


#! the text of a file that can create an object (a file without any, and without a call of a followed definition, is
#! not parsed)
CREATION_TEXT = re.compile(r"QoreObject|QoreReceiverCallerCreationScope|qore_new_caller_object|exec(?:Constructor"
                           r"|SystemConstructor|Copy)")


def read_sources(listed):
    """Returns {rel: (code, defs)} of the source files that can create objects or call a followed definition."""
    files = {}
    rest = []
    listed_paths = {path for path, _ in listed}
    for rel, path in sources():
        text = path.read_text(encoding="utf-8", errors="replace")
        if rel in listed_paths or CREATION_TEXT.search(text):
            files[rel] = PARSER.read_code(path)
        else:
            rest.append((rel, path, text))
    names = Scanner(files, listed).followed
    for rel, path, text in rest:
        if any(n in text for n in names):
            files[rel] = PARSER.read_code(path)
    return files


def scan(listed):
    """Scans the sources: returns (creations, scopes, unscoped, issues) as Scanner.scanText() for every file."""
    return scan_files(read_sources(listed), listed)


def scan_files(files, listed):
    """Scans the given {rel: (code, defs)}: returns (creations, scopes, unscoped, issues)."""
    scanner = Scanner(files, listed)
    creations, scopes, unscoped, issues = {}, {}, {}, []
    for rel, (code, defs) in files.items():
        c, s, u, i = scanner.scanText(rel, code, defs)
        creations.update(c)
        scopes.update(s)
        unscoped.update(u)
        issues += i
    return creations, scopes, unscoped, issues


def problems(listed, creations, scopes, unscoped=None, issues=()):
    """Returns the differences between the list and the scan (the results of scan())."""
    rv = []
    for key, issue in issues:
        # a scoped definition listed with no creations makes them in a callee that the scan does not match (its reason
        # names it): its scope covers no creation that the scan counts
        if issue.endswith("covers no creation") and listed.get(key, ("", 1))[:2] == ("scoped", 0):
            continue
        rv.append("%s %s: %s" % (key[0], key[1], issue))
    unscoped = unscoped or {}
    for key, count in sorted(creations.items()):
        path, name = key
        if key not in listed:
            rv.append("%s %s: %d creation(s) not in %s: decide scoped/internal/... (qore#9565)"
                      % (path, name, count, LIST.name))
            continue
        kind, lcount, _, n, lunscoped = listed[key]
        if lcount != count:
            rv.append("%s %s: %d creation(s), the list (line %d) has %s" % (path, name, count, n, lcount))
        elif kind == "scoped" and unscoped.get(key, 0) != lunscoped:
            rv.append("%s %s: %d creation(s) outside a creation scope, the list (line %d) has %d: each creation that "
                      "the definition returns must be in a scope" % (path, name, unscoped.get(key, 0), n, lunscoped))
    for key, (kind, lcount, _, n, _) in sorted(listed.items(), key=lambda i: i[1][3]):
        path, name = key
        if key not in creations and kind != "helper" and lcount:
            rv.append("line %d: %s %s: no creation found any more" % (n, path, name))
        has_scope = key in scopes
        if kind == "scoped" and not has_scope:
            rv.append("line %d: %s %s is scoped but has no creation scope" % (n, path, name))
    for key in sorted(scopes):
        path, name = key
        if listed.get(key, ("",))[0] != "scoped":
            rv.append("%s %s: a creation scope in a definition that the list does not have as scoped" % (path, name))
    return rv


class CallerCreationSitesTest(unittest.TestCase):
    def test_list_format(self):
        _, errors = read_list()
        self.assertEqual([], errors)

    def test_sites(self):
        listed, errors = read_list()
        self.assertEqual([], errors)
        files = read_sources(listed)
        self.assertEqual([], problems(listed, *scan_files(files, listed)))
        states, errors = read_states()
        self.assertEqual([], errors)
        self.assertEqual([], state_problems(listed, states, files))

    def test_states(self):
        """Each scoped definition has a decision about the state that its object shares, which the code matches."""
        src = """
qclass Alias [arg=X* x; ns=Qore];
qclass Ruled [arg=X* x; ns=Qore; flags=noQoreValues];
X Foo::alias() {
    ReferenceHolder<QoreObject> rv(qore_new_caller_object(self, QC_ALIAS, getProgram(), x), xsink);
    qore_object_private::get(**rv)->setSharedStateProvenance(*qore_object_private::get(*self));
    return rv.release();
}
X Foo::other() {
    return qore_new_caller_object(self, QC_ALIAS, getProgram(), x);
}
X Foo::ruled() {
    return qore_new_caller_object(self, QC_RULED, getProgram(), x);
}
"""
        code = PARSER.strip(src, False)
        files = {"lib/x.qpp": (code, PARSER.definitions_in(code, {}))}
        text = "".join("scoped lib/x.qpp Foo::%s 1\n" % n for n in ("alias", "other", "ruled"))
        listed, errors = read_list(text + "state lib/x.qpp Foo::alias own\n")
        self.assertEqual([], errors)

        def check(alias, other, ruled):
            states, bad = read_states("state lib/x.qpp Foo::alias %s\nstate lib/x.qpp Foo::other %s\n"
                                      "state lib/x.qpp Foo::ruled %s\n" % (alias, other, ruled))
            self.assertEqual([], bad)
            return state_problems(listed, states, files, {"lib/x.qpp": src}.get)

        self.assertEqual([], check("shared-source # r", "shared-refused # r", "own"))
        self.assertIn("shared-held does not hold", check("shared-source # r", "shared-held # r", "own")[0])
        for args, name in ((("own", "own", "own"), "alias"),
                           (("shared-source # r", "shared-source # r", "own"), "other"),
                           (("shared-source # r", "own", "shared-refused # r"), "ruled")):
            got = check(*args)
            self.assertEqual(1, len(got), got)
            self.assertIn("Foo::" + name, got[0])
        got = state_problems(listed, {("lib/x.qpp", "Foo::gone"): ("own", 7)}, files)
        self.assertEqual(3, sum("no state line" in i for i in got), got)
        self.assertTrue(any("Foo::gone has a state but is not scoped" in i for i in got), got)
        for line in ("state lib/x.qpp Foo::a", "state lib/x.qpp Foo::a new", "state lib/x.qpp Foo::a shared-plain",
                     "state lib/x.qpp Foo::a own\nstate lib/x.qpp Foo::a own"):
            self.assertEqual(1, len(read_states(line)[1]), line)

    def test_poll_operation_states(self):
        """The states of poll operations: the rule of their classes judges the C++ operation (qore#9732)."""
        src = """
qclass PollOp [arg=X* x; ns=Qore; values_visitor=qore_poll_operation_check_values];
X Foo::start() {
    ReferenceHolder<ThePollOp> poller(new ThePollOp(x), xsink);
    ReferenceHolder<QoreObject> rv(qore_new_caller_object(self, QC_POLLOP, getProgram(), *poller), xsink);
    HOLD
    return rv.release();
}
"""
        values = "static const std::type_info* const types[] = { &typeid(%s), };"
        listed, errors = read_list("scoped lib/x.qpp Foo::start 1\n")
        self.assertEqual([], errors)

        def check(state, hold="", op="OtherPollOp", header="", src=src):
            files = {}
            texts = {"lib/x.qpp": src.replace("HOLD", hold), POLL_VALUES: values % op, "include/x.h": header}
            for rel, text in texts.items():
                code = PARSER.strip(text, False)
                files[rel] = (code, PARSER.definitions_in(code, {}))
            states, bad = read_states("state lib/x.qpp Foo::start %s # r\n" % state)
            self.assertEqual([], bad)
            return state_problems(listed, states, files, texts.get)

        derived = "class ThePollOp final : public Base, public QorePollOperationValues {\n};"
        hold = 'qore_poll_op_set_member(rv, "sock", self->objectRefSelf(), xsink);'
        self.assertEqual([], check("shared-held", hold, op="ThePollOp"))
        self.assertEqual([], check("shared-held", hold, header=derived))
        self.assertEqual([], check("shared-refused"))
        for got in (check("shared-held", op="ThePollOp"), check("shared-held", hold),
                    check("shared-held", hold.replace("sock", "other"), op="ThePollOp"),
                    check("shared-held", hold.replace("(rv", "(poller"), op="ThePollOp"),
                    check("shared-held", "info->setKeyValue(\"sock\", self->objectRefSelf(), xsink);", op="ThePollOp"),
                    check("shared-refused", op="ThePollOp"),
                    check("shared-refused", header=derived)):
            self.assertEqual(1, len(got), got)
            self.assertIn("does not hold", got[0])

        # an object of a class with no values beside the operation (qore#9868)
        for flags, count in (("flags=noQoreValues", 0), ("values_visitor=other_values", 1)):
            both = "\nqclass Notifier [arg=N* n; ns=Qore; %s];" % flags + src
            created = "ReferenceHolder<QoreObject> n(new QoreObject(QC_NOTIFIER, getProgram(), en), xsink);"
            self.assertEqual(count, len(check("shared-refused", created, src=both)), flags)
            # the operation is accepted: the notifier does not hide it
            self.assertEqual(2, len(check("shared-refused", created, op="ThePollOp", src=both)), flags)
            # nothing is refused
            alone = both.replace("new ThePollOp(x)", "x")
            self.assertEqual(2, len(check("shared-refused", created, src=alone)), flags)

        # the class of the receiver is named to read its type: no object of it is created
        ruled = "\nqclass Notifier [arg=N* n; ns=Qore; values_visitor=other_values];" + src
        for function in ("qore_get_object_base_type", "qore_get_object_base_type_arg"):
            read = function + "(self, QC_NOTIFIER);"
            self.assertEqual([], check("shared-refused", read, src=ruled), read)
            # the type of another object, and an object of the class that is created beside it
            self.assertEqual(1, len(check("shared-refused", read.replace("self", "other"), src=ruled)), read)
            created = read + " new QoreObject(QC_NOTIFIER, pgm, en);"
            self.assertEqual(1, len(check("shared-refused", created, src=ruled)), read)

    def test_scanner(self):
        """The scan finds creations, helper calls and scopes in their definitions, and reports the differences."""
        src = """
QoreObject* make_helper(int x) {
    return new QoreObject(QC_X, getProgram());
}
// new QoreObject( in a comment does not count
X Foo::returned() {
    QoreReceiverCallerCreationScope creation_scope(self);
    return new QoreObject(QC_X, getProgram(), "new QoreObject(");
}
X Foo::viaHelper() {
    QoreReceiverCallerCreationScope creation_scope(self);
    return make_helper(1);
}
void Foo::keeps() {
    priv->member = new QoreObject(QC_X, getProgram());
}
X Foo::forCaller() {
    QoreObject* kept = new QoreObject(QC_X, getProgram());
    return qore_new_caller_object(self, QC_X, getProgram());
}
"""
        listed, errors = read_list("""
helper lib/x.cpp make_helper 1 # creates for its callers
scoped lib/x.cpp Foo::returned 1
scoped lib/x.cpp Foo::viaHelper 1
internal lib/x.cpp Foo::keeps 1 # the receiver's member
scoped lib/x.cpp Foo::forCaller 2:1 # keeps one, returns one
""")
        self.assertEqual([], errors)
        code = PARSER.strip(src, False)
        defs = PARSER.definitions_in(code, {})
        creations, scopes, unscoped, issues = scan_text("lib/x.cpp", code, defs, listed)
        self.assertEqual({("lib/x.cpp", "make_helper"): 1, ("lib/x.cpp", "Foo::returned"): 1,
                          ("lib/x.cpp", "Foo::viaHelper"): 1, ("lib/x.cpp", "Foo::keeps"): 1,
                          ("lib/x.cpp", "Foo::forCaller"): 2}, creations)
        self.assertEqual({("lib/x.cpp", "Foo::returned"): 1, ("lib/x.cpp", "Foo::viaHelper"): 1,
                          ("lib/x.cpp", "Foo::forCaller"): 1}, scopes)
        self.assertEqual({("lib/x.cpp", "make_helper"): 1, ("lib/x.cpp", "Foo::keeps"): 1,
                          ("lib/x.cpp", "Foo::forCaller"): 1}, unscoped)
        self.assertEqual([], issues)
        self.assertEqual([], problems(listed, creations, scopes, unscoped, issues))
        # a scoped definition listed with no creations (made by a callee that the scan does not match) may have a scope
        # that covers no counted creation
        empty = PARSER.strip("X Foo::viaApi() {\n    QoreReceiverCallerCreationScope creation_scope(self);\n"
                             "    return api->make();\n}\n", False)
        result = scan_text("lib/y.cpp", empty, PARSER.definitions_in(empty, {}), listed)
        self.assertEqual([(("lib/y.cpp", "Foo::viaApi"), "a creation scope that covers no creation")], result[3])
        zero, _ = read_list("scoped lib/y.cpp Foo::viaApi 0 # the object of api->make()\n")
        self.assertEqual([], problems(zero, *result))
        one, _ = read_list("scoped lib/y.cpp Foo::viaApi 1\n")
        self.assertTrue(any("covers no creation" in p for p in problems(one, *result)))
        # a new creation, a missing scope, a stale line, a scope where none belongs and a wrong count
        listed2 = dict(listed)
        del listed2[("lib/x.cpp", "Foo::keeps")]
        listed2[("lib/x.cpp", "Foo::gone")] = ("internal", 1, "r", 9, 0)
        listed2[("lib/x.cpp", "Foo::returned")] = ("internal", 2, "r", 2, 0)
        got = problems(listed2, creations, scopes)
        self.assertTrue(any("Foo::keeps: 1 creation(s) not in" in p for p in got), got)
        self.assertTrue(any("Foo::gone: no creation found" in p for p in got), got)
        self.assertTrue(any("Foo::returned: 1 creation(s), the list" in p for p in got), got)
        self.assertTrue(any("Foo::returned: a creation scope in a definition that" in p for p in got), got)
        listed3 = dict(listed)
        listed3[("lib/x.cpp", "Foo::keeps")] = ("scoped", 1, "", 5, 0)
        self.assertTrue(any("Foo::keeps is scoped but has no creation scope" in p
                            for p in problems(listed3, creations, scopes)))

    def scan_files(self, sources, list_text):
        """Scans the given {path: source} together; returns (problems, creations, scopes)."""
        listed, errors = read_list(list_text)
        self.assertEqual([], errors)
        files = {}
        for rel, src in sources.items():
            code = PARSER.strip(src, rel.endswith((".qm", ".qc")))
            files[rel] = (code, PARSER.definitions_in(code, PARSER.BASES))
        creations, scopes, unscoped, issues = scan_files(files, listed)
        return problems(listed, creations, scopes, unscoped, issues), creations, scopes

    def test_followed_callers(self):
        """A call of a definition that returns what it creates (or of a caller-scoped one) is a creation of its caller,
        which must be listed: the blind spots of the first version of the scan (qore#9565 review S1)."""
        sources = {
            "include/qore/intern/p.h": """
class qore_program_private {
    DLLLOCAL static QoreObject* getProgramControl(QoreProgram* p) {
        return new QoreObject(QC_PROGRAMCONTROL, p);
    }
};
""",
            "lib/QoreSocket.cpp": """
QoreValue SocketAcceptPollOperation::getOutput() const {
    if (accepted_socket) {
        return new QoreObject(QC_SOCKET, getProgram(), accepted_socket.release());
    }
    return QoreValue();
}
QoreValue OtherPollOperation::getOutput() const {
    return QoreValue();
}
""",
            "lib/QC_Program.qpp": """
qclass Program [arg=QoreProgram* p];
X Program::newLeak() {
    return qore_program_private::getProgramControl(p);
}
X Socket::newLeak2() {
    SocketAcceptPollOperation* accept_poller = new SocketAcceptPollOperation(xsink, s, false);
    return accept_poller->getOutput();
}
X Socket::notAccept() {
    OtherPollOperation* other = new OtherPollOperation();
    return other->getOutput();
}
X Foo::bar() {
    return new (std::nothrow) QoreObject(QC_X, getProgram());
}
X Foo::baz() {
    return new(std::nothrow) ::QoreObject{QC_X, getProgram()};
}
""",
        }
        base = """
caller-scoped include/qore/intern/p.h qore_program_private::getProgramControl 1 # for the caller of its callers
caller-scoped lib/QoreSocket.cpp SocketAcceptPollOperation::getOutput 1 # for the caller of its callers
"""
        got, creations, _ = self.scan_files(sources, base)
        # the cases of rv/probe/fool.py: each is a creation that must be decided
        self.assertTrue(any("Program::newLeak: 1 creation(s) not in" in p for p in got), got)
        self.assertTrue(any("Socket::newLeak2: 1 creation(s) not in" in p for p in got), got)
        self.assertTrue(any("Foo::bar: 1 creation(s) not in" in p for p in got), got)
        self.assertTrue(any("Foo::baz: 1 creation(s) not in" in p for p in got), got)
        # a call of a method of the same name of an unrelated class is not one
        self.assertNotIn(("lib/QC_Program.qpp", "Socket::notAccept"), creations)
        # listed and scoped, they pass; listed as scoped without a scope, they do not
        listed = base + """
scoped lib/QC_Program.qpp Program::newLeak 1
scoped lib/QC_Program.qpp Socket::newLeak2 1
internal lib/QC_Program.qpp Foo::bar 1 # kept
internal lib/QC_Program.qpp Foo::baz 1 # kept
"""
        got, _, _ = self.scan_files(sources, listed)
        self.assertTrue(any("Program::newLeak is scoped but has no creation scope" in p for p in got), got)
        self.assertTrue(any("Socket::newLeak2 is scoped but has no creation scope" in p for p in got), got)
        scoped = dict(sources)
        scoped["lib/QC_Program.qpp"] = scoped["lib/QC_Program.qpp"].replace(
            "    return qore_program_private::getProgramControl(p);",
            "    QoreReceiverCallerCreationScope creation_scope(self);\n"
            "    return qore_program_private::getProgramControl(p);").replace(
            "    return accept_poller->getOutput();",
            "    QoreReceiverCallerCreationScope creation_scope(self);\n    return accept_poller->getOutput();")
        got, _, _ = self.scan_files(scoped, listed)
        self.assertEqual([], got)

    def test_returning_definitions_are_followed(self):
        """An internal or no-receiver definition that returns what it creates is followed; one that keeps it is not."""
        sources = {
            "lib/a.cpp": """
static QoreObject* make_one(QoreProgram* pgm) {
    ReferenceHolder<QoreObject> o(new QoreObject(QC_X, pgm), nullptr);
    return o.release();
}
static void keep_one(Priv* p) {
    p->obj = new QoreObject(QC_X, getProgram());
}
X Foo::a() {
    return make_one(getProgram());
}
X Foo::b() {
    keep_one(priv);
    return QoreValue();
}
""",
        }
        got, creations, _ = self.scan_files(sources, """
no-receiver lib/a.cpp make_one 1
internal lib/a.cpp keep_one 1 # kept
""")
        self.assertEqual(1, creations.get(("lib/a.cpp", "Foo::a")), creations)
        self.assertNotIn(("lib/a.cpp", "Foo::b"), creations)
        self.assertTrue(any("Foo::a: 1 creation(s) not in" in p for p in got), got)

    def test_qpp_builtins_are_not_followed(self):
        """A builtin function or pseudo-method of a qpp file is not called by its name: its name is not followed."""
        sources = {
            "lib/Pseudo_QC_X.qpp": """
AbstractIterator <list>::iterator() [flags=CONSTANT] {
    return new QoreObject(QC_LISTITERATOR, getProgram());
}
""",
            "lib/b.cpp": """
void f() {
    ReferenceHolder<RegexMatchIterator> iterator(new RegexMatchIterator(), xsink);
    for (auto i = l.iterator(); i; ++i) {}
}
""",
        }
        got, creations, _ = self.scan_files(sources, "no-receiver lib/Pseudo_QC_X.qpp iterator 1\n")
        self.assertEqual([], got)
        self.assertNotIn(("lib/b.cpp", "f"), creations)

    def test_each_creation_is_scoped(self):
        """Each creation of a scoped definition must be in a creation scope, or be counted as unscoped on its line: the
        bypasses of the second review (qore#9565 review 2 S3, rv2/fool.py)."""
        merge = """
qclass ParseOptions [arg=QoreParseOptionsPriv* p];
ParseOptions ParseOptions::merge(string a) {
    return qore_new_caller_object(self, QC_PARSEOPTIONS, getProgram(), p->merge(a));
}
ParseOptions ParseOptions::merge(int a) {
    return qore_new_caller_object(self, QC_PARSEOPTIONS, getProgram(), p->merge(a));
}
ParseOptions ParseOptions::merge(ParseOptions a) {
    QoreReceiverCallerCreationScope creation_scope(self);
    return new QoreObject(QC_PARSEOPTIONS, getProgram(), p->merge(a));
}
"""
        line = "scoped lib/QC_ParseOptions.qpp ParseOptions::merge 3\n"
        got, _, _ = self.scan_files({"lib/QC_ParseOptions.qpp": merge}, line)
        self.assertEqual([], got)
        # one of three overloads unscoped
        got, _, _ = self.scan_files({"lib/QC_ParseOptions.qpp": merge.replace(
            "qore_new_caller_object(self, QC_PARSEOPTIONS, getProgram(), p->merge(a))",
            "new QoreObject(QC_PARSEOPTIONS, getProgram(), p->merge(a))", 1)}, line)
        self.assertTrue(any("ParseOptions::merge: 1 creation(s) outside a creation scope" in p for p in got), got)
        # the scope of one overload removed, the others still scoped
        got, _, _ = self.scan_files({"lib/QC_ParseOptions.qpp": merge.replace(
            "    QoreReceiverCallerCreationScope creation_scope(self);\n", "")}, line)
        self.assertTrue(any("ParseOptions::merge: 1 creation(s) outside a creation scope" in p for p in got), got)
        # one of several creations of a definition outside its scope (a scope in a block that ends before it)
        conn = """
X Client::startPollConnect() {
    if (a) {
        QoreReceiverCallerCreationScope creation_scope(self);
        return new QoreObject(QC_OP, getProgram(), op1);
    }
    if (b) {
        return new QoreObject(QC_OP, getProgram(), op2);
    }
    return qore_new_caller_object(self, QC_OP, getProgram(), op3);
}
"""
        got, _, _ = self.scan_files({"lib/c.cpp": conn}, "scoped lib/c.cpp Client::startPollConnect 3\n")
        self.assertTrue(any("Client::startPollConnect: 1 creation(s) outside a creation scope, the list (line 1) "
                            "has 0" in p for p in got), got)
        # listed with its unscoped creation and a reason, it passes
        got, _, _ = self.scan_files({"lib/c.cpp": conn},
                                    "scoped lib/c.cpp Client::startPollConnect 3:1 # the second one is kept\n")
        self.assertEqual([], got)
        # a scope that covers nothing, after an unscoped creation
        empty = """
X Foo::get() {
    QoreObject* rv = new QoreObject(QC_X, getProgram());
    {
        QoreReceiverCallerCreationScope creation_scope(self);
    }
    return rv;
}
"""
        got, _, _ = self.scan_files({"lib/e.cpp": empty}, "scoped lib/e.cpp Foo::get 1\n")
        self.assertTrue(any("Foo::get: a creation scope that covers no creation" in p for p in got), got)
        self.assertTrue(any("Foo::get: 1 creation(s) outside a creation scope" in p for p in got), got)
        # a null receiver, in a scope or for a creation for the caller
        null = """
X Foo::a() {
    return qore_new_caller_object(nullptr, QC_X, getProgram());
}
X Foo::b() {
    QoreReceiverCallerCreationScope creation_scope(nullptr);
    return new QoreObject(QC_X, getProgram());
}
"""
        got, _, _ = self.scan_files({"lib/n.cpp": null}, "scoped lib/n.cpp Foo::a 1\nscoped lib/n.cpp Foo::b 1\n")
        self.assertTrue(any("Foo::a: qore_new_caller_object() with a null receiver" in p for p in got), got)
        self.assertTrue(any("Foo::b: a creation scope with a null receiver" in p for p in got), got)
        self.assertTrue(any("Foo::a: 1 creation(s) outside a creation scope" in p for p in got), got)
        self.assertTrue(any("Foo::b: 1 creation(s) outside a creation scope" in p for p in got), got)

    def test_returned_variables_are_followed(self):
        """A definition that assigns what it creates to a variable and returns the variable is followed."""
        sources = {
            "lib/v.cpp": """
QoreObject* make_var(QoreProgram* pgm) {
    QoreObject* rv = new QoreObject(QC_X, pgm);
    rv->setValue("a", 1, nullptr);
    return rv;
}
QoreObject* make_assigned(QoreProgram* pgm) {
    QoreObject* rv;
    rv = new QoreObject(QC_X, pgm);
    return rv;
}
QoreObject* keep_var(Priv* p) {
    QoreObject* rv = new QoreObject(QC_X, getProgram());
    p->obj = rv;
    return nullptr;
}
X Foo::a() {
    return make_var(getProgram());
}
X Foo::b() {
    return make_assigned(getProgram());
}
X Foo::c() {
    keep_var(priv);
    return QoreValue();
}
""",
        }
        got, creations, _ = self.scan_files(sources, """
internal lib/v.cpp make_var 1 # returned to its internal callers
internal lib/v.cpp make_assigned 1 # returned to its internal callers
internal lib/v.cpp keep_var 1 # kept
""")
        self.assertTrue(any("Foo::a: 1 creation(s) not in" in p for p in got), got)
        self.assertTrue(any("Foo::b: 1 creation(s) not in" in p for p in got), got)
        self.assertNotIn(("lib/v.cpp", "Foo::c"), creations)

    def test_list_rules(self):
        _, errors = read_list("internal lib/x.cpp f 1\nbogus lib/x.cpp g 1\nscoped lib/x.cpp * -\n"
                              "internal lib/x.cpp h 0 # r\npending lib/x.cpp i 1 # later\n"
                              "pending lib/x.cpp j 1 # qore#9647\nno-receiver lib/y.cpp * -\n"
                              "internal lib/x.cpp k 2:1 # kept\nscoped lib/x.cpp l 2:1\nscoped lib/x.cpp m 1:2 # r\n"
                              "scoped lib/x.cpp n 2:1 # one kept\n")
        self.assertEqual(9, len(errors), errors)
        self.assertTrue(any("\"*\" is not a definition" in e for e in errors), errors)


if __name__ == "__main__":
    unittest.main()
