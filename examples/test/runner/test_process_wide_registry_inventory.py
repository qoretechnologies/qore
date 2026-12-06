#!/usr/bin/env python3
"""Every process-wide registry and every getter that hands a registered value out has a class (qore#8245).

A process-wide registry (a setting, a table of factories, a logger, a callback, a cache) is shared by every caller of
the process, and so by every tenant of a host that runs tenants in sandboxed Programs.  Code that a sandbox governs
cannot change one: each place that changes one calls a process-wide registration check (the C++ functions
qore_check_process_wide_registration(), qore_check_process_wide_registration_of() and
qore_process_wide_registration_of_allowed(), the Qore methods SandboxManager::checkProcessWideRegistration(),
SandboxManager::checkProcessWideRegistrationOf(), SandboxManager::isProcessWideRegistrationAllowed() and
SandboxManager::isProcessWideRegistrationAllowedFor()), refuses sandboxed callers (the C++ functions
qore_caller_is_restricted() and qore_caller_is_sandboxed(), the Qore method SandboxManager::isSandboxed()), or calls a
helper that does one of them.  What a registry stores is also seen by every caller that reads it back: an object
that a getter hands out live can be changed through the reference, so each registry is classed by what it stores and
how it hands it out, and the getters that hand a registered value out are listed with the registry's class.

These tests scan the C++ sources of the library and of the modules (include, lib, modules/*/src) and the standard
modules (qlib) for every function or method whose code calls one of the checks, one of the helpers that
process-wide-registries.txt next to this file lists (a bare call of a helper method counts in its class and in the
classes that inherit it), or qore_registered_object_hand_out() (the marker that a getter calls when it hands a
registered object out), and fail for each one that the list does not have, for each call that is in no definition that
the scan recognizes (the scanner must then learn the construct), for each entry of the list that the scan no longer
finds or that is not in its file, and for an unknown kind or class.  A line of the list is:

    <kind> <class> <path> <name>

where <name> is a function, Class::method (one line for all of its overloads) or module::<key> for a closure that a
module block assigns (module::init), and <kind> is:

    entry     a definition that changes a process-wide registry (or reads it for its caller, such as a lookup that
              refuses sandboxed callers)
    getter    a definition that hands a registered value out to its caller
    helper    a definition that makes the check for the definitions that call it (its callers are scanned as well
              and listed themselves); its class is "-"
    gate      a definition that refuses sandboxed callers access to process-wide state that is not a registry (the
              terminal, for example) or that decides only how it behaves for them; its class is "-"

and <class>, for an entry or a getter, is what the registry stores and how it hands it out:

    data-only             plain data (numbers, strings, settings, hashes and lists of them): nothing that a caller
                          can change through a reference
    never-handed-out      objects or code that no getter hands out to a caller
    frozen-on-publish     objects that are frozen (made read-only for every caller) when they are registered, so
                          that a getter can hand them out live
    copied-on-hand-out    objects that a getter copies before it hands them out
    handed-out-live:<g>   objects that a getter hands out live today; <g> (a to f) is the step of qore#8245's
                          migration that moves the registry to one of the classes above

A class may end with "+code" when the registry stores code (a call reference or closure, or an object that holds one):
the bound object and captures of the code are live state that the callback rule of qore#8245 covers.

A getter that calls none of the checks and does not mark what it hands out cannot be found by the scan: the getters of
the registries that are not data-only are listed with the kind "getter" all the same, and the tests check only that
they are in their files (and that they are not data-only: a data-only getter hands out nothing that a caller can
change, and is listed only when the scan finds it).  A new getter of such a registry must be added to the list by
hand.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).resolve().parent / "process-wide-registries.txt"

KINDS = {"entry", "getter", "helper", "gate"}
CLASSES = {"data-only", "never-handed-out", "frozen-on-publish", "copied-on-hand-out"} | {
    "handed-out-live:%s" % g for g in "abcdef"}

#! the checks and the hand-out marker in C++ sources
CPP_CHECKS = ("qore_check_process_wide_registration", "qore_check_process_wide_registration_of",
              "qore_process_wide_registration_of_allowed", "qore_caller_is_restricted", "qore_caller_is_sandboxed",
              "qore_registered_object_hand_out")

#! the checks in Qore sources (SandboxManager's static methods)
QORE_CHECKS = ("checkProcessWideRegistration", "checkProcessWideRegistrationOf", "isProcessWideRegistrationAllowed",
               "isProcessWideRegistrationAllowedFor", "isSandboxed", "isRestricted")

QORE_SUFFIXES = {".qm", ".qc"}

#! the files that implement the checks
EXCLUDED = {"lib/QC_SandboxManager.qpp", "lib/QoreSandboxManager.cpp"}

SUFFIXES = {".cpp", ".h", ".qpp", ".qm", ".qc"}

KEYWORDS = {"if", "for", "foreach", "while", "switch", "catch", "do", "else", "try", "sub", "return", "sizeof",
            "on_exit", "on_error", "on_success", "case", "new", "cast", "throw", "lambda", "elif", "in"}

#! a class header: its name (after an export macro) and the rest (its base classes)
CLASS_HEADER = re.compile(r"(?:^|[\s;])(?:qclass|class|struct)\s+(?:(?:DLLLOCAL|DLLEXPORT)\s+)?([A-Za-z_]\w*)(.*)",
                          re.S)
#! a Qore module block
MODULE_HEADER = re.compile(r"(?:^|\n)\s*module\s+\w+\s*$")
#! a closure that a module block assigns to a key (init = sub () {...})
MODULE_CLOSURE = re.compile(r"^\s*(\w+)\s*=\s*sub\s*\(.*\)\s*$", re.S)
#! C++ qualifiers after the parameters of a function
#! balanced parentheses, nested up to three levels deep
PARENS = r"\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)"
CPP_TRAILER = re.compile(r"(?:\b(?:const|override|final|volatile)|\bnoexcept\s*(?:%s)?|&&?"
                         r"|->\s*(?:decltype\s*%s|[\w:<>,\s*&]+))\s*$" % (PARENS, PARENS))
NAME = re.compile(r"([A-Za-z_~]\w*(?:::[A-Za-z_~]\w*)*)\s*$")


def sources():
    """Returns the files that the scan reads, as (relative path, path)."""
    tops = [ROOT / "include", ROOT / "lib", ROOT / "qlib"] + sorted((ROOT / "modules").glob("*/src"))
    for top in tops:
        for path in sorted(top.rglob("*")):
            rel = path.relative_to(ROOT).as_posix()
            if path.is_file() and path.suffix in SUFFIXES and rel not in EXCLUDED and "/test/" not in rel:
                yield rel, path


#! the start of a Qore regular expression literal, up to its first "/"
REGEX = re.compile(r"(?<=[=!]~)\s*(x|s|tr)?/")


def strip(text, qore):
    """Returns text with comments and the contents of string literals replaced by spaces (newlines are kept)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        # $# is Qore's implicit index, not a comment
        if (qore and c == "#" and not (i and text[i - 1] == "$")) or (not qore and text.startswith("//", i)):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif qore and REGEX.match(text, i):
            # a regular expression literal after =~ or !~: /.../, x/.../, s/.../.../, tr/.../.../
            m = REGEX.match(text, i)
            j = m.end()
            for _ in range(2 if m.group(1) in ("s", "tr") else 1):
                while j < n and text[j] != "/":
                    j += 2 if text[j] == "\\" else 1
                j += 1
            j = min(j, n)
            out.append(text[i:m.end()] + re.sub(r"[^\n/]", " ", text[m.end():j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and not (text[j] == "\n" and not qore):
                j += 2 if text[j] == "\\" else 1
            j = min(j, n)
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j]) + (c if j < n and text[j] == c else ""))
            i = j + 1 if j < n and text[j] == c else j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def definition_name(header):
    """Returns the name of the function or method whose header (the code before its "{") is given, or None."""
    h = header.strip()
    # a statement (foreach ... in (...), } else if (...), on_exit if (...)), not a definition
    first = re.match(r"[A-Za-z_]\w*", h)
    if first and first.group(0) in KEYWORDS:
        return None
    h = re.sub(r"\[[^\[\]]*\]\s*$", "", h).strip()
    while True:
        m = CPP_TRAILER.search(h)
        # a qualifier after the parameters (noexcept(...) ends with a ")" itself)
        if not m or not m.start() or (h.endswith(")") and not h[m.start():].startswith(("noexcept", "->"))):
            break
        h = h[:m.start()].strip()
    # a constructor's base class or member initializers: the header ends at the ")" before the ":"
    depth = 0
    for k, c in enumerate(h):
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if not depth and re.match(r"\s*:(?!:)", h[k + 1:]):
                h = h[:k + 1]
                break
    if not h.endswith(")"):
        return None
    depth = 0
    for k in range(len(h) - 1, -1, -1):
        if h[k] == ")":
            depth += 1
        elif h[k] == "(":
            depth -= 1
            if not depth:
                m = NAME.search(h[:k])
                if not m or m.group(1).split("::")[-1] in KEYWORDS:
                    return None
                # an assignment or an initializer, not a definition
                if "=" in h[:m.start()].split("\n")[-1]:
                    return None
                return m.group(1)
    return None


QUALIFIER = re.compile(r"((?:\w+::)+)$")


def calls(code, callees):
    """Returns the call sites in code of the callees: {offset: (callee, qualifying class, classes)}.

    callees maps a function or method name to the classes whose method it is (None for a bare function or a check):
    a method is called as Class::name(...) anywhere, or as name(...) in the class (classes is then given, for the
    caller to check).
    """
    rv = {}
    names = sorted(callees, key=len, reverse=True)
    # a call of a method of another object (obj.name(), ptr->name()) does not count; self.name(), $.name() and
    # this->name() are bare calls
    for m in re.finditer(r"(?:(?<=\bself\.)|(?<=\$\.)|(?<=\bthis->)|(?<![\w.>$]))(%s)\s*\("
                         % "|".join(re.escape(name) for name in names), code):
        name = m.group(1)
        classes = callees[name]
        qm = QUALIFIER.search(code, max(0, m.start() - 200), m.start())
        qual = qm.group(1).rstrip(":").split("::")[-1] if qm else None
        if classes is None:
            rv[m.start()] = (name, qual, None)
        elif qual:
            # the helper's class, or a class that inherits it
            if inherits(qual, classes):
                rv[m.start()] = (name, qual, None)
        else:
            rv[m.start()] = (name, None, classes)
    return rv


#! {class: {base class}} of every class that the scan has read (by the last component of their names)
BASES = {}


def base_names(rest):
    """Returns the base classes in the rest of a class header ("inherits A, B" or ": public A, private B")."""
    m = re.match(r"\s*(?:inherits\b|:(?!:))(.*)$", rest, re.S)
    if not m:
        return set()
    names = set()
    for part in m.group(1).split(","):
        words = [w for w in re.findall(r"[A-Za-z_][\w:]*", part)
                 if w not in ("public", "private", "protected", "virtual", "internal", "hierarchy")]
        if words:
            names.add(words[0].split("::")[-1])
    return names


def definitions_in(code):
    """Returns [(start, end, name)] for the functions and methods defined in code (without comments and strings).

    name is Class::method for a method (of the innermost class around it), module::<key> for a closure that a Qore
    module block assigns to a key (its init closure), and the name in the source otherwise.  A brace in parentheses (a
    default argument, a closure passed as an argument) is not a block: what is in it belongs to the block around it.
    """
    defs = []
    stack = []
    start = 0
    depth = 0
    for i, c in enumerate(code):
        if c == "{" and depth <= 0:
            header = code[start:i]
            cm = CLASS_HEADER.search(header)
            name = None if cm and not header.strip().endswith(")") else definition_name(header)
            if cm and not name:
                stack.append(("class", cm.group(1), i))
                BASES.setdefault(cm.group(1), set()).update(base_names(cm.group(2)))
            elif MODULE_HEADER.search(header):
                stack.append(("module", None, i))
            elif stack and stack[-1][0] == "module" and MODULE_CLOSURE.match(header):
                stack.append(("func", "module::" + MODULE_CLOSURE.match(header).group(1), i))
            elif name:
                cls = next((n for k, n, _ in reversed(stack) if k == "class"), None)
                stack.append(("func", name if "::" in name or not cls else "%s::%s" % (cls, name), i))
            else:
                stack.append(("block", None, i))
            start = i + 1
            depth = 0
        elif c == "}" and depth <= 0:
            if stack:
                kind, name, begin = stack.pop()
                if kind == "func":
                    defs.append((begin, i, name))
            start = i + 1
            depth = 0
        elif c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        elif c == ";" and depth <= 0:
            start = i + 1
    return defs


#! a Qore class header with base classes (in the source, before comments are removed)
QORE_INHERITS = re.compile(r"\bclass\s+(\w+)\s+inherits\s+([^{;]*)\{")


def read_bases(files):
    """Adds the base classes of the Qore classes in the files to BASES (a C++ class's are added when its file is
    read)."""
    for _, path in files:
        if path.suffix in QORE_SUFFIXES:
            text = path.read_text(encoding="utf-8", errors="replace")
            if "inherits" in text:
                for m in QORE_INHERITS.finditer(text):
                    BASES.setdefault(m.group(1), set()).update(base_names("inherits " + m.group(2)))


def inherits(cls, classes):
    """True if the class or one of its base classes (in the classes that the scan has read) is one of the classes."""
    seen = set()
    todo = [cls]
    while todo:
        c = todo.pop()
        if c in classes:
            return True
        if c not in seen:
            seen.add(c)
            todo.extend(BASES.get(c, ()))
    return False


_code = {}


def read_code(path):
    """Returns the code of the file without comments and the contents of string literals, and its definitions."""
    if path not in _code:
        code = strip(path.read_text(encoding="utf-8", errors="replace"), path.suffix in QORE_SUFFIXES)
        _code[path] = (code, None)
    code, defs = _code[path]
    if defs is None:
        defs = definitions_in(code)
        _code[path] = (code, defs)
    return code, defs


#! a name for the call sites that are in no definition that the scan recognizes
UNATTRIBUTED = "<no definition>"


def scan_file(rel, path, callees):
    """Returns {(path, definition): line} for the definitions in the file that call the callees.

    A call site that is in no definition that the scan recognizes is returned with the definition UNATTRIBUTED, so
    that it is reported, not missed.
    """
    code = read_code(path)[0]
    sites = calls(code, callees)
    if not sites:
        return {}
    defs = read_code(path)[1]
    found = {}
    for pos in sorted(sites):
        line_start = code.rfind("\n", 0, pos) + 1
        # the definition of a callee itself
        if re.match(r"\s*(?:(?:DLLEXPORT|DLLLOCAL)\s+)?(?:static\s+)?(?:int|bool|void)\s+$", code[line_start:pos]):
            continue
        # the definition of a callee itself: its header, up to the "{" of a definition of that name
        name = sites[pos][0]
        if any(d[0] > pos and d[2].split("::")[-1] == name and not re.search(r"[;{}]", code[pos:d[0]])
               for d in defs):
            continue
        # the innermost definition around the call
        around = [d for d in defs if d[0] < pos < d[1]]
        if not around:
            found.setdefault((rel, UNATTRIBUTED), code.count("\n", 0, pos) + 1)
            continue
        name = max(around, key=lambda d: d[0])[2]
        classes = sites[pos][2]
        # a bare call of a helper method: in its class or in a class that inherits it
        if classes is not None and ("::" not in name or not inherits(name.split("::")[-2], classes)):
            continue
        found.setdefault((rel, name), code.count("\n", 0, pos) + 1)
    return found


def read_list():
    """Returns {(path, name): (kind, class, line number)}."""
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").split("\n"), 1):
        line = line.split("#", 1)[0].strip()
        # a line without four fields is reported by test_kinds_and_classes
        if len(line.split()) == 4:
            kind, cls, path, name = line.split()
            rv[(path, name)] = (kind, cls, n)
    return rv


_scans = {}


def scan(listed=None):
    """Returns {(path, definition): line} for every definition that calls a check, a listed helper or the marker."""
    if listed is None:
        listed = read_list()
    key = frozenset(k for k, v in listed.items() if v[0] == "helper")
    if key not in _scans:
        _scans[key] = scan_helpers(key)
    return _scans[key]


def scan_helpers(helper_keys):
    """Returns {(path, definition): line} for every definition that calls a check, one of the helpers or the marker."""
    files = list(sources())
    read_bases(files)
    texts = {}
    callees = {}
    found = {}
    while True:
        new = {}
        for rel, path in files:
            if rel not in texts:
                texts[rel] = path.read_text(encoding="utf-8", errors="replace")
            checks = QORE_CHECKS if path.suffix in QORE_SUFFIXES else CPP_CHECKS
            file_callees = dict(callees, **{name: None for name in checks})
            if not any(name in texts[rel] for name in file_callees):
                continue
            new.update(scan_file(rel, path, file_callees))
        helpers = {}
        for key in new:
            if key in helper_keys:
                cls, _, method = key[1].rpartition("::")
                helpers.setdefault(method, set()).add(cls.split("::")[-1] if cls else None)
        changed = False
        for method, classes in helpers.items():
            if None in classes:
                if callees.get(method, ()) is not None:
                    callees[method] = None
                    changed = True
            elif callees.get(method, set()) is not None:
                merged = callees.get(method, set()) | classes
                if merged != callees.get(method):
                    callees[method] = merged
                    changed = True
        found = new
        if not changed:
            return found


_definitions = {}


def definitions(path):
    """Returns the names of the functions and methods that the file (relative to the repository) defines."""
    if path not in _definitions:
        p = ROOT / path
        _definitions[path] = {name for _, _, name in read_code(p)[1]} if p.is_file() else set()
    return _definitions[path]


def valid_class(kind, cls):
    """True if the class is valid for the kind."""
    if kind in ("helper", "gate"):
        return cls == "-"
    # a data-only registry stores no code
    return cls[:-5] in CLASSES - {"data-only"} if cls.endswith("+code") else cls in CLASSES


class ProcessWideRegistryInventoryTest(unittest.TestCase):
    def scan_text(self, name, text, callees):
        """Scans a file with the given name and text in a temporary directory."""
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / name
            path.write_text(text, encoding="utf-8")
            return scan_file(name, path, callees)

    def test_scan_finds_entries(self):
        found = scan()
        self.assertGreater(len(found), 200, "the scan finds the definitions of the process-wide registries")
        # a check, a check through a chain of helpers, and the hand-out marker
        for key in (("lib/ql_misc.qpp", "set_signal_handler"),
                    ("qlib/DataProvider/DataProvider.qc", "DataProvider::registerFactory"),
                    ("qlib/DataProvider/DataProviderTypeCache.qc", "DataProviderTypeCache::registerType"),
                    ("lib/QC_LazySharedValue.qpp", "LazySharedValue::get")):
            self.assertIn(key, found)

    def test_scanner(self):
        checks = {name: None for name in QORE_CHECKS}
        # $# is not a comment; a string with a brace or a "#" does not change the nesting
        rv = self.scan_text("a.qc", "class A {\n    f() {\n        map $#, (1,);\n        string s = \"{#\";\n"
                            "    }\n    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("a.qc", "A::g"): 7}, rv)
        # a closure belongs to the method around it; a constructor with a base class constructor call
        rv = self.scan_text("b.qc", "class B inherits A {\n    constructor(int x) : A(x) {\n"
                            "        code c = sub () { SandboxManager::isSandboxed(); };\n    }\n}\n", checks)
        self.assertEqual({("b.qc", "B::constructor"): 3}, rv)
        # qpp flags with a ";" in them, and the C++ check
        rv = self.scan_text("c.qpp", "/** doc; with {braces} */\nnothing f(code c) [dom=PROCESS;flags=NAMED_ARGS] {\n"
                            "    if (qore_check_process_wide_registration_of(\"x\", nullptr, 0, xsink)) {\n"
                            "        return QoreValue();\n    }\n}\n",
                            {name: None for name in CPP_CHECKS})
        self.assertEqual({("c.qpp", "f"): 3}, rv)
        # a regular expression literal with a brace in it
        rv = self.scan_text("f.qc", "class F {\n    f(string p) {\n        list<string> v = (p =~ x/\\{([^\\}]*)}/g);\n"
                            "    }\n    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("f.qc", "F::g"): 6}, rv)
        # a foreach statement is not a definition: the method around it keeps its class
        rv = self.scan_text("e.qc", "class E {\n    f() {\n        foreach auto x in (l) {\n        }\n    }\n"
                            "    g() {\n        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("e.qc", "E::g"): 7}, rv)
        # the definition of a helper is not a call
        rv = self.scan_text("r.qc", "class R {\n    private:internal checkChange(string p, *bool r) {\n    }\n}\n",
                            {"checkChange": {"R"}})
        self.assertEqual({}, rv)
        # a helper's bare call counts only in its class, a qualified call anywhere
        helper = {"checkChange": {"R"}}
        rv = self.scan_text("d.qc", "class R {\n    set() {\n        checkChange();\n    }\n}\n"
                            "class O {\n    set() {\n        checkChange();\n    }\n"
                            "    other() {\n        R::checkChange();\n    }\n}\n", helper)
        self.assertEqual({("d.qc", "R::set"): 3, ("d.qc", "O::other"): 11}, rv)
        # a subclass calls an inherited helper bare
        rv = self.scan_text("g.qc", "class S inherits public R {\n    set() {\n        checkChange();\n    }\n}\n",
                            helper)
        self.assertEqual({("g.qc", "S::set"): 3}, rv)
        # a helper called through self; a method of another object with the helper's name does not count
        rv = self.scan_text("m.qc", "class R {\n    set() {\n        self.checkChange();\n    }\n"
                            "    other(Foo f) {\n        f.checkChange();\n    }\n}\n", helper)
        self.assertEqual({("m.qc", "R::set"): 3}, rv)
        # synchronized methods; braces in default arguments
        rv = self.scan_text("h.qc", "class H {\n    synchronized static f() {\n        SandboxManager::isSandboxed();\n"
                            "    }\n    static g(hash<auto> o = {}, hash<X> x = <X>{}) {\n"
                            "        SandboxManager::isSandboxed();\n    }\n}\n", checks)
        self.assertEqual({("h.qc", "H::f"): 3, ("h.qc", "H::g"): 6}, rv)
        # a closure passed as an argument belongs to the method around it
        rv = self.scan_text("i.qc", "class I {\n    f() {\n        call(sub () {\n            if (x) {\n"
                            "                SandboxManager::isSandboxed();\n            }\n        });\n    }\n}\n",
                            checks)
        self.assertEqual({("i.qc", "I::f"): 5}, rv)
        # a module's init closure
        rv = self.scan_text("j.qm", "module J {\n    version = \"1.0\";\n    init = sub () {\n"
                            "        if (SandboxManager::isSandboxed()) {\n            return;\n        }\n    };\n}\n",
                            checks)
        self.assertEqual({("j.qm", "module::init"): 4}, rv)
        # C++ qualifiers after the parameters; an export macro before a class name
        cpp = {name: None for name in CPP_CHECKS}
        rv = self.scan_text("k.cpp", "class DLLLOCAL K : public Base {\n    int f() const override {\n"
                            "        return qore_caller_is_restricted();\n    }\n    void g() const noexcept(true) {\n"
                            "        qore_caller_is_sandboxed();\n    }\n};\n", cpp)
        self.assertEqual({("k.cpp", "K::f"): 3, ("k.cpp", "K::g"): 6}, rv)
        # a helper called through $. or this->, or qualified with a class that inherits it
        rv = self.scan_text("n.qc", "class S inherits R {\n    set() {\n        $.checkChange();\n    }\n}\n"
                            "class O {\n    set() {\n        S::checkChange();\n    }\n}\n", helper)
        self.assertEqual({("n.qc", "S::set"): 3, ("n.qc", "O::set"): 8}, rv)
        rv = self.scan_text("o.cpp", "class R {\n    int f() {\n        return this->checkChange();\n    }\n};\n",
                            helper)
        self.assertEqual({("o.cpp", "R::f"): 3}, rv)
        # C++ trailing return types and nested noexcept
        rv = self.scan_text("p.cpp", "auto f(int a) -> decltype(a) {\n    return qore_caller_is_sandboxed();\n}\n"
                            "void g() noexcept(noexcept(h())) {\n    qore_caller_is_sandboxed();\n}\n", cpp)
        self.assertEqual({("p.cpp", "f"): 2, ("p.cpp", "g"): 5}, rv)
        # a call in no definition that the scan recognizes is reported, not missed
        rv = self.scan_text("l.qc", "SandboxManager::isSandboxed();\n", checks)
        self.assertEqual({("l.qc", UNATTRIBUTED): 1}, rv)
        # also a bare call of a helper method
        rv = self.scan_text("q.cpp", "struct R {\n    bool operator()(int a) const {\n        return checkChange();\n"
                            "    }\n};\n", helper)
        self.assertEqual({("q.cpp", UNATTRIBUTED): 3}, rv)

    def test_every_call_is_attributed(self):
        # a check that the scan cannot attribute to a definition would be missed: the scanner must learn the construct
        unattributed = ["%s line %d" % (k[0], v) for k, v in sorted(scan().items()) if k[1] == UNATTRIBUTED]
        self.assertEqual([], unattributed, "calls of the checks or of the helpers that are in no definition that the "
                         "scan recognizes")

    def test_every_definition_is_listed(self):
        listed = read_list()
        unlisted = ["%s %s (line %d)" % (k[0], k[1], v) for k, v in sorted(scan(listed).items())
                    if k not in listed and k[1] != UNATTRIBUTED]
        self.assertEqual([], unlisted, "definitions that change, check or hand out a process-wide registry and that "
                         "%s does not list with a kind and a class (see this test's description)" % LIST.name)

    def test_list_is_current(self):
        listed = read_list()
        found = scan(listed)
        stale = ["line %d: %s %s" % (v[2], k[0], k[1]) for k, v in sorted(listed.items())
                 if k not in found and (v[0] != "getter" or v[1].split("+")[0] in ("data-only", "never-handed-out")
                                        or k[1] not in definitions(k[0]))]
        self.assertEqual([], stale, "entries of %s that the scan does not find (a getter that the scan does not find: "
                         "that its file does not define, or of a registry that is data-only or never handed out)"
                         % LIST.name)

    def test_kinds_and_classes(self):
        lines = [line.split("#", 1)[0].split() for line in LIST.read_text(encoding="utf-8").split("\n")]
        lines = [line for line in lines if line]
        bad = [" ".join(line) for line in lines if len(line) != 4 or line[0] not in KINDS
               or not valid_class(line[0], line[1])]
        self.assertEqual([], bad, "lines of %s with an unknown kind or a class that is not valid for it" % LIST.name)
        keys = [(line[2], line[3]) for line in lines if len(line) == 4]
        self.assertEqual([], sorted({"%s %s" % k for k in keys if keys.count(k) > 1}), "duplicate entries")


if __name__ == "__main__":
    unittest.main()
