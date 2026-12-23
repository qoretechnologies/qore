#!/usr/bin/env python3
"""The process-wide registries of the standard modules refuse changes from sandboxed code.

A registry, lookup, resolver, serializer, codec, schema or type cache that a standard module keeps in a static
member or a global variable is used by every caller of the module, and so by every tenant of a host that runs tenants
in sandboxed Programs: an entry that one tenant registers, replaces or removes changes what the module does for the
others (qore#6747).  A functional domain tag (such as PROCESS_CONTROL) does not refuse sandboxed code that the host
gives the domain, so every method that changes such a registry refuses sandboxed callers itself, with
DataProvider::checkSharedRegistration() (DATA-PROVIDER-REGISTRATION-DENIED), the data provider catalog's checks, or
SandboxManager::isSandboxed().

These tests scan the sources of the standard modules (qlib) for the public static methods of public classes and the
public functions whose names are those of a registry's mutators (register..., deregister..., unregister...,
set...Lookup, set...Resolver, set...Filter, set...Logger, ..., replace..., remove..., clear...), and for the
mutators of the classes whose process-wide instance a module gives to its callers (SharedInstanceClasses), and fail
for each one whose code calls none of those checks and that shared-registry-checks.txt next to this file does not
list, and for each entry of the list that no longer exists.  The list gives each entry a category:

    delegates     every change is made through a method that makes the check (ex: a wrapper that registers the
                  module's codecs with RestSchemaActionCodecs::registerCodec())
    module-load   the registration is made only while a module is being loaded, and returns its entry only to it
    caller-check  the mutator refuses restricted callers with a check of its own (of the immediate caller), and adds at
                  most one entry for each Program (ex: ImplicitModuleTransaction::registerScopeOwner())
    callbacks     a registry of callbacks that qore#6743 covers
    factories     a registry of factories that qore#6744 covers
    tokens        a cache of credential tokens that qore#6745 covers

A check that only refuses a sandboxed caller does not keep a value that the registry stores from being changed later:
code that a sandbox governs that the host lends such an object could change what every caller of the registry uses.
So a checked mutator that stores a value that is not a scalar passes that value to a helper that checks and marks it
as registered (SandboxManager::checkProcessWideRegistrationOf(), markProcessWideRegistrationOf(), a module's
checkSharedRegistrationOf(), the data provider catalog's checkPublicationOf() with its publication, or a helper of
the same file that calls one of them), or shared-registry-marks.txt next to this file lists it with a category
(qore#6948):

    deferred      the value-aware check of the registry is deferred (the reason is in a comment at the check)
    host-hook     a hook or handler that only code that no sandbox governs may set, and that holds no state that
                  governed code could reach
    thread-local  a value of the calling thread's own, which ends with the operation of the thread that uses it

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import functools
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"
LIST = Path(__file__).resolve().parent / "shared-registry-checks.txt"
MARKS_LIST = Path(__file__).resolve().parent / "shared-registry-marks.txt"
MARK_CATEGORIES = {"deferred", "host-hook", "thread-local"}

#! the helpers that check and mark a value that a registry stores (freezePublishedObjects() registers the value that it
#! publishes; qore#6947); DataProviderSandboxState::checkPublicationOf() marks
#! the value of code that a sandbox governs, and the publication that follows it (publish()) registers the value of
#! other code (qore#8245); DataProviderSandboxState::checkDeferredInitOf() checks a deferred initialization so, or
#! only its caller when it runs at once as restricted code (qore#6948)
MARK = re.compile(r"\b(checkProcessWideRegistrationOf|markProcessWideRegistrationOf|checkSharedRegistrationOf|"
                  r"checkRegistrationOf|checkDeferredInitOf|checkPublicationOf|mayRegisterSharedValue|markSharedValue|"
                  r"checkNotGoverned|checkChildRegistration|"
                  r"checkPublishedIndexChange|freezePublishedObjects)\s*\(")
#! a call of a helper and its arguments (one line)
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(([^()]*(?:\([^()]*\)[^()]*)*)\)")
#! a parameter of a scalar type, which no one can change after the registry stored it
SCALAR = re.compile(r"^\s*\*?(string|int|bool|softbool|float|number|date|binary|softint|softstring|softfloat|"
                    r"softnumber|softdate)\s+\w+")
#! the mutators that only take a value away
REMOVAL = re.compile(r"(^|::)(deregister|unregister|remove|clear)")

CATEGORIES = {"delegates", "module-load", "caller-check", "callbacks", "factories", "tokens"}

#! the classes whose process-wide instance a module gives to its callers: all of their mutators are checked
SharedInstanceClasses = {"DataProviderTypeCache", "YamlTagHandlerRegistry"}

NAME = re.compile(r"^(register|deregister|unregister|tryRegister|set[A-Z]\w*(Lookup|Resolver|Filter|Callback|Callbacks|"
                  r"Handler|Serializer|Deserializer|Hook|Logger|Codec|Factory|BuildMode|EnvironmentVariable)$|replace|"
                  r"registerOrReplace|remove(Type|Scheme|Handler|Codec|Factory|App|Cached|Schema|Resolver|Lookup|"
                  r"Catalog|Listener)|clear|add\w*ToCache$|\w*_register_|\w*_unregister_)")
CHECK = re.compile(r"isSandboxed\(\)|checkRegistration\(|checkSharedRegistration\(|checkChildRegistration\(|"
                   r"mayRegisterShared\(|checkChange\(|checkPublishedIndexChange\(|checkProcessWideCallback\(|"
                   r"checkNotSandboxed\(|"
                   r"checkProcessWideRegistration(Of)?\(|isProcessWideRegistrationAllowed(For)?\(|"
                   r"markProcessWideRegistrationOf\(|"
                   r"checkRegistrationOf\(|checkDeferredInitOf\(|checkPublicationOf\(|checkSharedRegistrationOf\(|"
                   r"mayRegisterSharedValue\(|checkNotRestricted\(|"
                   r"DataProviderSandboxState::checkRegistrationAdmission\(|"
                   r"(?:DataProvider|SandboxManager)::freezePublishedObjects\(")

#! the child data provider registries: a child class that one caller registers is created for every caller that
#! browses the provider, with that caller's connection, so these mutators must refuse sandboxed callers themselves
#! and cannot be listed (qore#6744); the base class's method only raises UNSUPPORTED-ERROR
CHILD_REGISTRY = re.compile(r"::(register|deregister)Child$")
CHILD_REGISTRY_BASE = {("qlib/DataProvider/AbstractDataProvider.qc", "AbstractDataProvider::registerChild")}
CLASS = re.compile(r"^\s*((?:public|final|abstract|\s)*)class\s+([A-Za-z_]\w*)\b")
STATIC = re.compile(r"^\s*((?:public|private(?::\w+)?|static|synchronized|abstract|\s)*)\bstatic\b\s*((?:public|"
                    r"private(?::\w+)?|synchronized|\s)*)(?:[\w:<>*,\s]+?\s+)?([A-Za-z_]\w*)\s*\([^;]*$")
METHOD = re.compile(r"^\s*((?:public|private(?::\w+)?|synchronized|\s)*)(?:[\w:<>*,\s]+?\s+)?([A-Za-z_]\w*)\s*\([^;]*$")
SUB = re.compile(r"^\s*public\s+(?:[\w:<>*,\s]+?\s+)?sub\s+([A-Za-z_]\w*)\s*\(")


def body(lines, i):
    """Returns the text of the function or method that starts at line i."""
    depth = 0
    started = False
    out = []
    for j in range(i, min(i + 600, len(lines))):
        out.append(lines[j])
        depth += lines[j].count("{") - lines[j].count("}")
        if "{" in lines[j]:
            started = True
        if started and depth <= 0:
            break
    return "\n".join(out)


def scan(bodies=None):
    """Returns {(path, name): checked} for the mutators of process-wide registries; fills \a bodies with
    {(path, name): (body, file text)} if given."""
    found = {}
    for path in sorted(list(QLIB.rglob("*.qm")) + list(QLIB.rglob("*.qc"))):
        rel = path.relative_to(ROOT).as_posix()
        lines = path.read_text(encoding="utf-8", errors="replace").split("\n")
        depth = 0
        classes = []
        for i, line in enumerate(lines):
            s = re.sub(r'"(\\.|[^"\\])*"', '""', line)
            s = re.sub(r"#.*$", "", s)
            m = CLASS.match(s)
            if m and "{" in s:
                classes.append((m.group(2), depth, "public" in m.group(1)))
            cls = classes[-1] if classes and depth == classes[-1][1] + 1 else None
            name = None
            if cls and cls[2]:
                sm = STATIC.match(s)
                if sm and "private" not in sm.group(1) + sm.group(2) and NAME.match(sm.group(3)):
                    name = "%s::%s" % (cls[0], sm.group(3))
                elif not sm and cls[0] in SharedInstanceClasses:
                    mm = METHOD.match(s)
                    if (mm and "private" not in mm.group(1) and NAME.match(mm.group(2))
                            and mm.group(2) not in ("constructor", "destructor")):
                        name = "%s::%s" % (cls[0], mm.group(2))
            elif not classes:
                fm = SUB.match(s)
                if fm and NAME.match(fm.group(1)):
                    name = fm.group(1)
            if name:
                b = body(lines, i)
                found[(rel, name)] = bool(CHECK.search(b))
                if bodies is not None:
                    bodies[(rel, name)] = (b, lines)
            depth += s.count("{") - s.count("}")
            while classes and depth <= classes[-1][1]:
                classes.pop()
    return found


def marking_helpers(lines):
    """Returns the names of the helpers of a file whose own code calls a helper that marks a value."""
    rv = set()
    text = "\n".join(lines)
    for m in re.finditer(r"^\s*(?:(?:public|private(?::\w+)?|static|synchronized)\s+)*(?:[\w:<>*]+\s+)?"
                         r"([A-Za-z_]\w*)\s*\([^;{]*\)\s*(?:\[[^\]]*\]\s*)?\{", text, re.M):
        i = text.count("\n", 0, m.start())
        if MARK.search(body(lines, i)):
            rv.add(m.group(1))
    return rv


def value_params(b):
    """Returns the names of the parameters of a function or method that are not of a scalar type."""
    sig = b.split("{", 1)[0]
    m = re.search(r"\((.*)\)", sig, re.S)
    rv = []
    for p in (m.group(1).split(",") if m else []):
        p = p.split("=", 1)[0].strip()
        if p and not SCALAR.match(p):
            rv.append(re.split(r"\s+", p)[-1])
    return rv


@functools.lru_cache(maxsize=None)
def unmarked():
    """Returns the checked mutators that store a value that is not a scalar and do not pass it to a helper that marks
    it."""
    bodies = {}
    found = scan(bodies)
    rv = []
    helpers_of = {}
    for k, checked in sorted(found.items()):
        if not checked or REMOVAL.search(k[1]):
            continue
        b, lines = bodies[k]
        params = value_params(b)
        if not params:
            continue
        if k[0] not in helpers_of:
            helpers_of[k[0]] = marking_helpers(lines)
        helpers = helpers_of[k[0]]
        code = b.split("{", 1)[1] if "{" in b else ""
        marked = False
        for cm in CALL.finditer(code):
            if (MARK.match(cm.group(0)) or cm.group(1) in helpers) \
                    and any(re.search(r"\b%s\b" % re.escape(p), re.sub(r'"(\\.|[^"\\])*"', '""', cm.group(2)))
                            for p in params):
                marked = True
                break
        if not marked:
            rv.append(k)
    return tuple(rv)


def read_marks_list():
    rv = {}
    for n, line in enumerate(MARKS_LIST.read_text(encoding="utf-8").split("\n"), 1):
        line = line.split("#", 1)[0].strip()
        if line:
            category, path, name = line.split()
            rv[(path, name)] = (category, n)
    return rv


def read_list():
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").split("\n"), 1):
        line = line.split("#", 1)[0].strip()
        if line:
            category, path, name = line.split()
            rv[(path, name)] = (category, n)
    return rv


class SharedRegistryChecksTest(unittest.TestCase):
    def test_scan_finds_mutators(self):
        found = scan()
        self.assertGreater(len(found), 30, "the scan finds the registry mutators of the standard modules")
        self.assertTrue(found.get(("qlib/RestSchemaActions/RestSchemaActionCodecs.qc",
                                   "RestSchemaActionCodecs::registerCodec")), "a checked mutator is found as checked")

    def test_mutators_are_checked(self):
        listed = read_list()
        unchecked = ["%s %s" % k for k, checked in sorted(scan().items()) if not checked and k not in listed]
        self.assertEqual([], unchecked, "mutators of process-wide registries that refuse no sandboxed caller and that "
                         "%s does not list with a category (see this test's description)" % LIST.name)

    def test_child_registries_are_checked(self):
        found = scan()
        sites = {k: v for k, v in found.items() if CHILD_REGISTRY.search(k[1]) and k not in CHILD_REGISTRY_BASE}
        self.assertGreater(len(sites), 30, "the scan finds the child data provider registries")
        unchecked = ["%s %s" % k for k, checked in sorted(sites.items()) if not checked]
        self.assertEqual([], unchecked, "child data provider registries that do not refuse sandboxed callers")
        listed = ["%s %s" % k for k in sorted(read_list()) if CHILD_REGISTRY.search(k[1])]
        self.assertEqual([], listed, "child data provider registries cannot be listed in %s" % LIST.name)

    def test_list_is_current(self):
        listed = read_list()
        found = scan()
        stale = ["line %d: %s %s" % (v[1], k[0], k[1]) for k, v in listed.items() if found.get(k) is not False]
        self.assertEqual([], stale, "entries of %s that are not unchecked mutators" % LIST.name)
        bad = ["line %d: %s" % (v[1], v[0]) for v in listed.values() if v[0] not in CATEGORIES]
        self.assertEqual([], bad, "unknown categories")


class SharedRegistryMarksTest(unittest.TestCase):
    def test_stored_values_are_marked(self):
        listed = read_marks_list()
        rest = ["%s %s" % k for k in unmarked() if k not in listed]
        self.assertEqual([], rest, "checked mutators of process-wide registries that store a value that is not a "
                         "scalar without marking it, and that %s does not list (see this test's description)"
                         % MARKS_LIST.name)

    def test_marks_list_is_current(self):
        listed = read_marks_list()
        current = set(unmarked())
        stale = ["line %d: %s %s" % (v[1], k[0], k[1]) for k, v in listed.items() if k not in current]
        self.assertEqual([], stale, "entries of %s that are not unmarked mutators" % MARKS_LIST.name)
        bad = ["line %d: %s" % (v[1], v[0]) for v in listed.values() if v[0] not in MARK_CATEGORIES]
        self.assertEqual([], bad, "unknown categories")

    def test_marking_is_detected(self):
        self.assertNotIn(("qlib/FileLocationHandler/FileLocationHandler.qc", "FileLocationHandler::registerHandler"),
                         unmarked(), "a value passed to a marking helper of the same file is marked")
        self.assertNotIn(("qlib/DataProvider/DataProvider.qc", "DataProvider::setGlobalLogger"), unmarked(),
                         "a value passed to a marking helper of the same file is marked")


if __name__ == "__main__":
    unittest.main()
