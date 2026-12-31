#!/usr/bin/env python3
"""The function-local statics of the code that Qore code runs are never destroyed (qore#8424).

Qore code can run while the static objects of the process are destroyed: a module can hold a Program in an object
with static storage duration (QoreProgramHelper), whose destruction at exit() runs the destructors of the Program's
objects, and they call functions, lower code to IR, verify, compile and interpret it, parse new code and match types.
A function-local static object is destroyed in the reverse order of the end of its construction, which is its first
use: one first used after the module was loaded is destroyed before the module's Program, and that code then uses a
destroyed object (a freed buffer of a std::vector or std::string, the nodes of a map, a destroyed mutex: libc++ throws
std::system_error for a lock of a destroyed std::mutex, which ends the process).  On glibc such a use often appears to
work, as the freed memory is not reused yet, so the end-to-end tests (qore/misc/program-cleanup-at-exit.qtest,
qore/misc/teardown-statics-at-exit/teardown-statics-at-exit.qtest) find it only on some platforms or under valgrind;
this scan is the check that works on every platform.
The thread-local objects of the thread that calls exit() are destroyed even before the static objects, so code run then
on that thread must not use a thread-local object with a destructor either.

These tests scan the sources of the code that Qore code runs (FILES: function and method calls, call references, IR
lowering, verification, analysis and interpretation, JIT and AOT compilation and their run time, type matching, lazy
shared values, statement blocks) for function-local statics, for objects at namespace scope and for thread-local
objects in any scope, and the other sources of the library (LOCAL_FILES: any of its code can run at exit) for
function-local statics (qore#8450), and their .cpp sources (NAMESPACE_FILES) for objects at namespace scope too
(qore#8458; a std::mutex is not trivially destructible with libc++), and fail for each one that is not trivially
destructible: a static object that
code can use at exit is bound to an object that is never destroyed (QoreNeverDestroyed<T>, whose object is not
destroyed and is accessed with no load, or static T& x = *new T(...); or a pointer), a thread-local one is a pointer
to an object that a scope owns (an intrusive stack of RAII helpers) or is held by QoreTeardownSafeTls
(include/qore/intern/QoreTeardownSafeTls.h, qore#8448), and constant data has a type without a destructor
(constexpr, scalars, arrays of them, std::atomic).  An object of a type that the scan cannot judge, but that has no
destructor, is accepted when its file asserts it (static_assert(std::is_trivially_destructible_v<T>), which the
compiler checks), or is listed in
teardown-statics-allowlist.txt next to this file with the reason, as is a known case with the issue that tracks it.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import functools
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
ALLOWLIST = Path(__file__).resolve().parent / "teardown-statics-allowlist.txt"

#! the sources of the code that Qore code runs, relative to the root of the repository (glob patterns)
FILES = (
    "lib/Function.cpp",
    "lib/FunctionCallNode.cpp",
    "lib/CallReferenceNode.cpp",
    "lib/StatementBlock.cpp",
    "lib/QoreIR*.cpp",
    "lib/QoreJIT*.cpp",
    "lib/JITRuntime.cpp",
    "lib/QoreAOT*.cpp",
    "lib/QoreTypeInfo.cpp",
    "lib/QoreLazyShared.cpp",
    "lib/QoreModuleIsolation.cpp",
)

#! the other sources of the library, whose function-local statics are scanned too (qore#8450): the code of FILES calls
#! the rest of the library
LOCAL_FILES = (
    "lib/*.cpp",
    "lib/*.qpp",
    "lib/*.h",
    "include/qore/*.h",
    "include/qore/intern/*.h",
    # the binary modules built in this repository: their code runs in the library's process, also at exit, when a
    # Program that uses a module is destroyed (#8548)
    "modules/*/src/**/*.cpp",
    "modules/*/src/**/*.qpp",
    "modules/*/src/**/*.h",
)

#! the other sources of the library whose objects at namespace scope are scanned too (qore#8458): the code of FILES
#! calls the rest of the library; not the .qpp sources, whose class and function definitions the scan cannot read
NAMESPACE_FILES = (
    "lib/*.cpp",
    "modules/*/src/**/*.cpp",
)

#! the sources matched by LOCAL_FILES that are not part of the library (the code generator)
NOT_LIBRARY = (
    "lib/qpp.cpp",
)

#! directories of third-party code that a module includes as it is (relative paths with a trailing slash): linenoise-ng,
#! whose state the line editor of the REPL uses only while it reads a line
THIRD_PARTY_DIRS = (
    "modules/linenoise/src/linenoise/",
)


def not_scanned(rel):
    """Returns True if the source is not part of the library or is third-party code"""
    return rel in NOT_LIBRARY or rel.startswith(THIRD_PARTY_DIRS)

#! the types of statics that have no destructor
TRIVIAL_TYPE = re.compile(
    r"^(?:const\s+)?(?:volatile\s+)?"
    r"(?:bool|char|wchar_t|char(?:8|16|32)_t|signed|unsigned|short|int|int64|long|float|double|ssize_t|off_t|time_t"
    # the standard integer typedefs, also with std::
    r"|(?:std::)?(?:size_t|ptrdiff_t|u?intptr_t|u?intmax_t|u?int(?:_least|_fast)?(?:8|16|32|64)_t)"
    # Qore's scalar typedefs (include/qore/common.h)
    r"|qore_(?:type|size|offset|classid|program_id)_t|std::atomic<[^;=]*>|QoreEnvFlag|QoreLazyValue\w*"
    # POSIX and standard types without a destructor; not std::mutex and the other standard locks, which libc++
    # destroys (it calls pthread_mutex_destroy())
    r"|dev_t|ino_t|pthread_\w+_t|std::once_flag|std::terminate_handler"
    # an object that is never destroyed (include/qore/intern/QoreNeverDestroyed.h, qore#8450)
    r"|QoreNeverDestroyed(?:Local)?<[^;=]*>)(?![\w:])")

#! a declaration whose name is a pointer or a reference: what it points to is not destroyed by its end
POINTER_OR_REFERENCE = re.compile(r"[*&]\s*(?:const\s+)?[A-Za-z_][\w:]*\s*(?:=|\(|\{|\[|$)"
    # a pointer to a function, or a reference to an array
    r"|\(\s*[*&]\s*[A-Za-z_][\w:]*\s*\)")

#! an assertion that a type has no destructor: static_assert(std::is_trivially_destructible_v<T>, ...) or
#! static_assert(std::is_trivially_destructible<T>::value, ...)
TRIVIALLY_DESTRUCTIBLE_ASSERT = re.compile(
    r"\bstatic_assert\s*\(\s*std::is_trivially_destructible"
    r"(?:_v\s*<\s*([A-Za-z_][\w:]*)\s*>|\s*<\s*([A-Za-z_][\w:]*)\s*>\s*::\s*value)")

#! scopes that are not function bodies
NON_FUNCTION_SCOPE = re.compile(r"\b(?:class|struct|union|namespace|enum)\b")


#! a comment, or a string or character literal (a quote after a letter, a digit or '_' separates digits)
COMMENT_OR_LITERAL = re.compile(
    r"//[^\n]*|/\*.*?(?:\*/|\Z)|\"(?:\\.|[^\"\\\n])*\"?|(?<![\w])'(?:\\.|[^'\\\n])*'?", re.S)


def blank_literal(m):
    """Returns a comment replaced by spaces, or a literal with its contents replaced by spaces; line breaks are kept"""
    tok = m.group(0)
    if tok[0] == "/":
        return re.sub(r"[^\n]", " ", tok)
    end = tok[-1] if len(tok) > 1 and tok[-1] == tok[0] and not re.search(r"(?<!\\)(?:\\\\)*\\.$", tok) else ""
    return tok[0] + re.sub(r"[^\n]", " ", tok[1:len(tok) - len(end)]) + end


@functools.lru_cache(maxsize=None)
def strip_comments_and_strings(text):
    """Returns the C/C++ source with its comments and the contents of its string and character literals replaced by
    spaces; line breaks are kept, so that line numbers stay the same"""
    return COMMENT_OR_LITERAL.sub(blank_literal, text)


def blank_directives(text):
    """Returns the source with its preprocessor directives (with their continuation lines) replaced by spaces: they are
    not part of declarations"""
    return re.sub(r"(?m)^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


#! a directive of a preprocessor conditional
CONDITIONAL_DIRECTIVE = re.compile(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b")

#! a directive that starts another branch of a preprocessor conditional
OTHER_BRANCH = re.compile(r"(?m)^[ \t]*#[ \t]*(?:elif|else)\b")


def branches(text):
    """Returns the variants of the source (without comments and strings) to scan, without directives: the first and
    the last branch of each of its preprocessor conditionals (see one_branch()), or the source if it has no
    conditional with more than one branch"""
    if not OTHER_BRANCH.search(text):
        return [blank_directives(text)]
    return [blank_directives(one_branch(text, False)), blank_directives(one_branch(text, True))]


def one_branch(text, last):
    """Returns the source (without comments and strings, with its directives) with all but one branch of each of its
    preprocessor conditionals replaced by spaces, line breaks kept: the first branch, or the last one if last is True

    The branches of a conditional may each open a block (if (a) { #else if (b) { #endif), so the braces of only one
    of them can be read; a static declared in another branch is found when that branch is the one kept
    """
    lines = text.split("\n")
    # for each open conditional: [index of its current branch, index of the kept branch or None if unknown yet]
    cond = []
    if last:
        # the number of branches of each conditional, by the line of its #if
        count = {}
        stack = []
        for i, line in enumerate(lines):
            m = "#" in line and CONDITIONAL_DIRECTIVE.match(line)
            if not m:
                continue
            d = m.group(1)
            if d.startswith("if"):
                stack.append(i)
                count[i] = 1
            elif d in ("elif", "else") and stack:
                count[stack[-1]] += 1
            elif d == "endif" and stack:
                stack.pop()
    for i, line in enumerate(lines):
        m = "#" in line and CONDITIONAL_DIRECTIVE.match(line)
        if m:
            d = m.group(1)
            if d.startswith("if"):
                cond.append([0, (count.get(i, 1) - 1) if last else 0])
            elif d in ("elif", "else") and cond:
                cond[-1][0] += 1
            elif d == "endif" and cond:
                cond.pop()
            continue
        if any(c[0] != c[1] for c in cond):
            lines[i] = " " * len(line)
    return "\n".join(lines)


def opens_function_body(head):
    """Returns True if the text before an opening brace (since the last ';', '{' or '}') starts a function body or a
    block of statements"""
    head = head.strip()
    if re.search(r"=\s*$", head):
        # an initializer
        return False
    if NON_FUNCTION_SCOPE.search(head) and not re.search(r"\)\s*(?:const\s*)?(?:noexcept\s*)?(?:->[^{]*)?$", head):
        return False
    return (not head
        or bool(re.search(r"\)\s*(?:const\s*)?(?:noexcept(?:\([^)]*\))?\s*)?(?:->[^{]*)?(?:override\s*)?(?:final\s*)?$",
            head))
        or bool(re.search(r"\b(?:else|try|do)\s*$", head))
        or bool(re.search(r"(?:\bcase\b[^;{}]*|\bdefault\s*):\s*$", head))
        or bool(re.search(r"\)\s*:\s*[^{}]*$", head)))


@functools.lru_cache(maxsize=None)
def function_local_statics(text):
    """Returns (line, declaration) for each static declared in a function body of the source, in any branch of its
    preprocessor conditionals"""
    stripped = strip_comments_and_strings(text)
    if not re.search(r"\bstatic\b", stripped):
        return []
    found = []
    for s in branches(stripped):
        found += [f for f in function_local_statics_in(text, s) if f not in found]
    return sorted(found)


def function_local_statics_in(text, s):
    """Returns (line, declaration) for each static declared in a function body of the source s (text without comments,
    strings, directives and the other branches of its conditionals); line numbers are those of text"""
    stack = []
    start = 0
    found = []
    for m in re.finditer(r"[{};]|\bstatic\b", s):
        tok = m.group(0)
        if tok == "{":
            stack.append("function" if opens_function_body(s[start:m.start()]) else "other")
            start = m.end()
        elif tok == "}":
            if stack:
                stack.pop()
            start = m.end()
        elif tok == ";":
            start = m.end()
        elif not s[start:m.start()].strip() and stack and stack[-1] == "function":
            end = s.find(";", m.start())
            decl = " ".join(s[m.start():end].split())
            # a function defined in a function body is not an object
            if re.match(r"static\s+[^=({]*\([^)]*\)\s*(?:const\s*)?\{", decl):
                continue
            if re.search(r"\bthread_local\b", decl):
                # see thread_locals()
                continue
            found.append((text.count("\n", 0, m.start()) + 1, decl))
    return found


#! a declaration at namespace scope that is not an object: a type, an alias, a template, a declaration of an object
#! defined elsewhere
NOT_AN_OBJECT = re.compile(r"^(?:typedef|using|template|class|struct|enum|union|friend|static_assert|namespace|extern"
    r"|asm)\b")

#! the start of an object declaration: specifiers, a type, and the name of the first object (including Class::member
#! out-of-line static data member definitions and array references; qore#8518)
OBJECT_DECLARATION = re.compile(r"^(?:(?:static|const|constinit|inline|volatile|DLLLOCAL|DLLEXPORT)\s+)*[A-Za-z_][\w:]*"
    r"(?:\s*<.*>)?(?:\s*(?:const\s*)?[*&])*\s*(?:[A-Za-z_][\w:]*|\(\s*[*&]\s*[A-Za-z_][\w:]*\s*\))"
    r"\s*(?:\[[^]]*\]\s*)*(?:=|\(|\{|,|$)", re.S)

#! a parameter of a function declaration: a type and a name
PARAMETER = re.compile(r"(?:^|,)\s*(?:const\s+)?[A-Za-z_][\w:]*(?:<[^()]*>)?\s*[*&]*\s+[*&]*[A-Za-z_]\w*\s*(?:=[^,]*)?"
    r"(?=,|$)")


@functools.lru_cache(maxsize=None)
def namespace_scope_objects(text):
    """Returns (line, declaration) for each object declared at namespace scope in the source (not in a function or a
    class), in any branch of its preprocessor conditionals; thread-local objects are left to thread_locals()"""
    found = []
    for s in branches(strip_comments_and_strings(text)):
        found += [f for f in namespace_scope_objects_in(text, s) if f not in found]
    return sorted(found)


def namespace_scope_objects_in(text, s):
    """Returns (line, declaration) for each object declared at namespace scope in the source s (text without comments,
    strings, directives and the other branches of its conditionals); line numbers are those of text"""
    # the kinds of the open blocks: "namespace", "init" (the initializer of a declaration at namespace scope) or
    # another block
    stack = []
    start = 0
    found = []
    for m in re.finditer(r"[{};]", s):
        tok = m.group(0)
        at_ns = all(k == "namespace" for k in stack)
        if tok == "{":
            head = s[start:m.start()]
            if stack and stack[-1] == "init":
                stack.append("init")
            elif re.search(r"\bnamespace\b[^;{}]*$|\bextern\s*\"\s*\"\s*$", head):
                stack.append("namespace")
                start = m.end()
            elif at_ns and re.search(r"=\s*$", head):
                # the declaration goes on after its initializer
                stack.append("init")
            else:
                stack.append("other")
                start = m.end()
        elif tok == "}":
            if (stack.pop() if stack else None) != "init":
                start = m.end()
        elif stack and stack[-1] == "init":
            # a ';' in an initializer (a lambda)
            continue
        else:
            # without the invocations of macros before it (they need no ';')
            head = s[start:m.start()]
            macros = re.match(r"\s*(?:[A-Z_][A-Z0-9_]*\s*\([^()]*\)\s*)*", head)
            first = start + macros.end()
            decl = " ".join(head[macros.end():].split())
            start = m.end()
            if not at_ns or not decl or NOT_AN_OBJECT.match(decl) or re.search(r"\bthread_local\b", decl):
                continue
            if not OBJECT_DECLARATION.match(decl):
                continue
            if re.search(r"=\s*(?:default|delete)$", decl):
                continue
            params = re.match(r"[^=(]*\((.*)\)\s*(?:const\s*)?(?:noexcept\s*)?$", decl)
            if params and (not params.group(1).strip() or PARAMETER.search(params.group(1))
                    or re.match(r"(?:(?:static|inline)\s+)*void\s+\w+\s*\(", decl)):
                # a function declaration
                continue
            found.append((text.count("\n", 0, first) + 1, decl))
    return found


def thread_locals(text):
    """Returns (line, declaration) for each thread-local object defined in the source, in any scope"""
    s = blank_directives(strip_comments_and_strings(text))
    found = []
    for m in re.finditer(r"\bthread_local\b", s):
        start = max(s.rfind(";", 0, m.start()), s.rfind("{", 0, m.start()), s.rfind("}", 0, m.start())) + 1
        end = s.find(";", m.start())
        decl = " ".join(s[start:end].split())
        if re.match(r"extern\b", decl):
            # defined elsewhere
            continue
        # from the first keyword of the declaration
        found.append((text.count("\n", 0, start + len(s[start:m.start()]) - len(s[start:m.start()].lstrip())) + 1,
            decl))
    return found


def trivially_destructible_types(text):
    """Returns the names of the types that the source asserts to have no destructor (outside comments)

    A name is taken for the whole file: two types of the same name in one file (local classes of two functions) where
    only one is asserted would both pass; give such types names of their own"""
    return frozenset(a or b for a, b in TRIVIALLY_DESTRUCTIBLE_ASSERT.findall(strip_comments_and_strings(text)))


def needs_review(decl, trivial_types=frozenset()):
    """Returns True if the static declaration may have a destructor; trivial_types: the names of the types that the
    source asserts to have none (trivially_destructible_types())"""
    rest = re.sub(r"^(?:(?:static|inline|constinit|thread_local|DLLLOCAL|DLLEXPORT|alignas\([^()]*\))\s+)*", "",
        decl)
    if re.match(r"constexpr\b", rest) or re.search(r"\bconstexpr\b", decl.split("=")[0]):
        # constant data: the compiler checks that it has no destructor
        return False
    # the declarator before its initializer, with template arguments removed
    declarator = re.split(r"\s=\s|=\s*\*?new\b|=\[|=\{", rest, maxsplit=1)[0]
    while re.search(r"<[^<>]*>", declarator):
        declarator = re.sub(r"<[^<>]*>", "", declarator)
    # the members of a type defined in the declaration
    while re.search(r"\{[^{}]*\}", declarator):
        declarator = re.sub(r"\{[^{}]*\}", "", declarator)
    if POINTER_OR_REFERENCE.search(declarator):
        return False
    if TRIVIAL_TYPE.match(rest):
        return False
    # an object (or an array of objects) of a type that the source asserts to have no destructor
    m = re.match(r"(?:const\s+)?(?:volatile\s+)?([A-Za-z_][\w:]*)\s+[A-Za-z_]", rest)
    if m and m.group(1) in trivial_types:
        return False
    if re.match(r"auto\s+\w+\s*=\s*\[", rest):
        # a lambda without captures
        return False
    return True


def scan_local_files():
    """Returns (path, line, declaration) for each function-local static of LOCAL_FILES (but those of FILES, which
    scan() returns) that may have a destructor (qore#8450)"""
    scanned = {path for pattern in FILES for path in ROOT.glob(pattern)}
    found = []
    for pattern in LOCAL_FILES:
        for path in sorted(ROOT.glob(pattern)):
            rel = path.relative_to(ROOT).as_posix()
            if path in scanned or not_scanned(rel):
                continue
            text = path.read_text(errors="replace")
            trivial_types = trivially_destructible_types(text)
            for line, decl in function_local_statics(text):
                if needs_review(decl, trivial_types):
                    found.append((rel, line, decl))
    return found


def scan_namespace_scope():
    """Returns (path, line, declaration) for each object at namespace scope of FILES (qore#8450) and NAMESPACE_FILES
    (qore#8458) that may have a destructor"""
    found = []
    seen = set()
    for pattern in FILES + NAMESPACE_FILES:
        for path in sorted(ROOT.glob(pattern)):
            rel = path.relative_to(ROOT).as_posix()
            if path in seen or not_scanned(rel):
                continue
            seen.add(path)
            text = path.read_text(errors="replace")
            trivial_types = trivially_destructible_types(text)
            for line, decl in namespace_scope_objects(text):
                if needs_review(decl, trivial_types):
                    found.append((rel, line, decl))
    return found


def scan_class_statics():
    """Returns (path, line, declaration) for each out-of-line class static data member defined in lib/*.cpp and
    lib/*.qpp that may have a destructor (qore#8518)"""
    found = []
    for pattern in ("lib/*.cpp", "lib/*.qpp"):
        for path in sorted(ROOT.glob(pattern)):
            rel = path.relative_to(ROOT).as_posix()
            if rel in NOT_LIBRARY:
                continue
            is_qpp = rel.endswith(".qpp")
            text = path.read_text(errors="replace")
            trivial_types = trivially_destructible_types(text)
            for line, decl in namespace_scope_objects(text):
                if is_qpp and (re.search(r"\)\s*\[", decl) or re.match(r"const\s+[A-Za-z_]\w*::", decl)):
                    continue
                head = re.split(r"\s*=|\(|\{", decl, maxsplit=1)[0]
                while re.search(r"<[^<>]*>", head):
                    head = re.sub(r"<[^<>]*>", "", head)
                tokens = re.findall(r"[A-Za-z_][\w:]*", head)
                if not tokens or "::" not in tokens[-1]:
                    continue
                if needs_review(decl, trivial_types):
                    found.append((rel, line, decl))
    return found


def load_allowlist():
    """Returns {(path, declaration prefix): reason}"""
    entries = {}
    for line in ALLOWLIST.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        path, prefix, reason = [part.strip() for part in line.split("|", 2)]
        entries[(path, prefix)] = reason
    return entries


def scan():
    """Returns (path, line, declaration) for each function-local static of FILES that may have a destructor"""
    found = []
    for pattern in FILES:
        for path in sorted(ROOT.glob(pattern)):
            rel = path.relative_to(ROOT).as_posix()
            text = path.read_text(errors="replace")
            trivial_types = trivially_destructible_types(text)
            for line, decl in function_local_statics(text) + thread_locals(text):
                if needs_review(decl, trivial_types):
                    found.append((rel, line, decl))
    return found


class TeardownStaticsTest(unittest.TestCase):
    def test_files_exist(self):
        for pattern in FILES:
            self.assertTrue(list(ROOT.glob(pattern)), pattern)

    def test_no_destructible_function_local_static(self):
        allowlist = load_allowlist()
        bad = [f"{path}:{line}: {decl[:120]}" for path, line, decl in scan()
            if not any(path == p and decl.startswith(prefix) for (p, prefix) in allowlist)]
        self.assertEqual([], bad, "function-local statics and thread-local objects that code run at exit can use "
            "after their destruction; bind a static to an object that is never destroyed (static T& x = *new T(...);) "
            "or make it constant data without a destructor (qore#8424); hold a thread-local object with "
            "QoreTeardownSafeTls or make it a pointer to an object that a scope owns (qore#8448)")

    def test_no_destructible_function_local_static_in_library(self):
        allowlist = load_allowlist()
        bad = [f"{path}:{line}: {decl[:120]}" for path, line, decl in scan_local_files()
            if not any(path == p and decl.startswith(prefix) for (p, prefix) in allowlist)]
        self.assertEqual([], bad, "function-local statics of the library that code run at exit can use after their "
            "destruction; make them QoreNeverDestroyedLocal<T> or constant data without a destructor (qore#8450)")

    def test_no_destructible_namespace_scope_object(self):
        allowlist = load_allowlist()
        bad = [f"{path}:{line}: {decl[:120]}" for path, line, decl in scan_namespace_scope()
            if not any(path == p and decl.startswith(prefix) for (p, prefix) in allowlist)]
        self.assertEqual([], bad, "objects at namespace scope that code run at exit can use after their destruction; "
            "make them QoreNeverDestroyed<T> (and bind the name to the object with a reference) or constant data "
            "without a destructor (qore#8450)")

    def test_no_destructible_class_static_in_library(self):
        allowlist = load_allowlist()
        bad = [f"{path}:{line}: {decl[:120]}" for path, line, decl in scan_class_statics()
            if not any(path == p and decl.startswith(prefix) for (p, prefix) in allowlist)]
        self.assertEqual([], bad, "class static data members of the library that code run at exit can use after their "
            "destruction; make them references to QoreNeverDestroyed<T> objects or trivially destructible with a "
            "static_assert (qore#8518)")

    def test_module_sources_scanned(self):
        """The sources of the binary modules built in this repository are scanned, but their third-party code (#8548)"""
        local = {path.relative_to(ROOT).as_posix() for pattern in LOCAL_FILES for path in ROOT.glob(pattern)}
        namespace = {path.relative_to(ROOT).as_posix() for pattern in NAMESPACE_FILES for path in ROOT.glob(pattern)}
        for rel in ("modules/dataframe/src/df_atomic_file.cpp", "modules/dataframe/src/DataFrame.cpp"):
            self.assertIn(rel, local)
            self.assertIn(rel, namespace)
            self.assertFalse(not_scanned(rel), rel)
        self.assertIn("modules/dataframe/src/ql_dataframe.qpp", local)
        vendored = "modules/linenoise/src/linenoise/linenoise.cpp"
        self.assertIn(vendored, namespace)
        self.assertTrue(not_scanned(vendored))
        # the module's own sources around the vendored library are scanned
        self.assertFalse(not_scanned("modules/linenoise/src/linenoise-module.cpp"))
        # no allowlist entry hides the dataframe module's statics that are never destroyed now
        for path, prefix in load_allowlist():
            self.assertFalse(path == "modules/dataframe/src/df_atomic_file.cpp", prefix)
            self.assertFalse(path == "modules/dataframe/src/df_csv.cpp" and "mutex" in prefix, prefix)

    def test_allowlist_entries_exist(self):
        found = scan() + scan_local_files() + scan_namespace_scope() + scan_class_statics()
        for (path, prefix), reason in load_allowlist().items():
            self.assertTrue(reason, (path, prefix))
            self.assertTrue(any(p == path and d.startswith(prefix) for p, _, d in found),
                f"stale entry: {path} | {prefix}")


class ScannerTest(unittest.TestCase):
    """The scanner itself: what it takes as a function-local static, and which ones it judges"""
    def statics(self, code):
        return [decl for _, decl in function_local_statics(code)]

    def test_function_body(self):
        code = "int f(int a) {\n    static std::string s;\n    return 0;\n}\n"
        self.assertEqual(["static std::string s"], self.statics(code))
        self.assertTrue(needs_review("static std::string s"))

    def test_class_member_is_not_local(self):
        code = "class A {\n    static std::string s;\n    void f() const {\n        static std::mutex m;\n    }\n};\n"
        self.assertEqual(["static std::mutex m"], self.statics(code))

    def test_namespace_scope_is_not_local(self):
        code = "namespace {\nstatic std::vector<int> v;\n}\nstatic std::string g;\n"
        self.assertEqual([], self.statics(code))

    def test_initializer_braces(self):
        code = "void f() {\n    int a[] = {1, 2};\n    static const std::vector<int> v = {1, 2};\n}\n"
        self.assertEqual(["static const std::vector<int> v = {1, 2}"], self.statics(code))

    def test_lambda_and_member_init(self):
        code = "A::A() : x(1) {\n    auto l = []() {\n        static std::string s;\n    };\n}\n"
        self.assertEqual(["static std::string s"], self.statics(code))

    def test_comments_and_strings(self):
        code = "void f() {\n    // static std::string a;\n    const char* p = \"{ static std::string b; }\";\n}\n"
        self.assertEqual([], self.statics(code))

    def test_thread_locals_in_any_scope(self):
        code = ("namespace {\nthread_local std::vector<int> v;\n}\n"
            "#ifdef DEBUG\nstatic thread_local int n = 0;\n#endif\n"
            "extern thread_local std::string e;\nvoid f() {\n    static thread_local std::string s;\n"
            "    thread_local std::string t;\n}\n")
        self.assertEqual([(2, "thread_local std::vector<int> v"), (5, "static thread_local int n = 0"),
            (9, "static thread_local std::string s"), (10, "thread_local std::string t")], thread_locals(code))
        # not also taken as a function-local static
        self.assertEqual([], self.statics(code))

    def test_case_block(self):
        code = "void f(int k) {\n    switch (k) {\n        case 1: {\n            static std::string s;\n        }\n"\
            "        default: {\n            static std::string d;\n        }\n    }\n}\n"
        self.assertEqual(["static std::string s", "static std::string d"], self.statics(code))

    def test_preprocessor_branches(self):
        # each branch opens a block: only one of them is read at a time
        code = ("void f(int a) {\n#ifdef X\n    if (a) {\n#else\n    if (!a) {\n#endif\n        static std::string s;\n"
            "    }\n}\nvoid g() {\n#if defined(X)\n    static std::string x;\n#elif Y\n    static std::string y;\n"
            "#else\n    static std::string z;\n#endif\n}\nstatic std::string n;\n")
        self.assertEqual(["static std::string s", "static std::string x", "static std::string z"], self.statics(code))
        self.assertEqual([(19, "static std::string n")], namespace_scope_objects(code))

    def test_namespace_scope_objects(self):
        code = ("namespace {\nstd::mutex m;\n}\nstatic std::map<int, int> a, // first\n    b;\nint f(int x);\n"
            "static void g(A* p, bool b = true);\nvoid h() {\n    static std::string s;\n}\nclass C {\n"
            "    static std::string t;\n};\nstatic QoreNeverDestroyed<std::mutex> n;\nMACRO(x)\n"
            "const T table[] = {{1, 2}, {3, [] () { return 4; }()}};\nvoid k();\nA::A() = default;\n"
            "static QoreForkStdMutex h(m, QFLR_LEAF, \"m\");\nthread_local std::string tls;\n"
            "extern std::string e;\nusing T = std::string;\n")
        self.assertEqual([(2, "std::mutex m"), (4, "static std::map<int, int> a, b"),
            (14, "static QoreNeverDestroyed<std::mutex> n"),
            (16, "const T table[] = {{1, 2}, {3, [] () { return 4; }()}}"),
            (19, "static QoreForkStdMutex h(m, QFLR_LEAF, \" \")")], namespace_scope_objects(code))

    def test_never_destroyed_registers_no_exit_handler(self):
        """A static object in a function has a type without a destructor: compilers register an empty one with
        __cxa_atexit() at the first use, whose lock a child created with fork() can wait for forever (qore#9941)"""
        code = (ROOT / "include/qore/intern/QoreNeverDestroyed.h").read_text(encoding="utf-8")
        self.assertRegex(code, r"static_assert\(std::is_trivially_destructible_v<QoreNeverDestroyedLocal>")
        found = []
        seen = 0
        paths = {path for pattern in FILES + LOCAL_FILES for path in ROOT.glob(pattern)}
        for path in sorted(paths):
            text = path.read_text(errors="replace")
            if "QoreNeverDestroyed" not in text:
                continue
            rel = path.relative_to(ROOT).as_posix()
            for line, decl in function_local_statics(text):
                seen += "QoreNeverDestroyedLocal<" in decl
                if self.registers_destructor(decl):
                    found.append(f"{rel}:{line}: {decl[:120]}")
        self.assertEqual([], found, "static objects in functions whose destructor can be registered at the first use; "
            "make them QoreNeverDestroyedLocal<T>")
        # the scan sees the declarations
        self.assertGreater(seen, 40)

    def test_namespace_scope_storage(self):
        """An object at namespace scope is held in the type that is constant-initialized if the object can be"""
        paths = {path for pattern in FILES + LOCAL_FILES for path in ROOT.glob(pattern)}
        found = [f"{path.relative_to(ROOT).as_posix()}:{line}: {decl[:120]}" for path in sorted(paths)
            for line, decl in self.namespace_scope_local_storage(path.read_text(errors="replace"))]
        self.assertEqual([], found, "objects at namespace scope in the type of objects in functions; make them "
            "QoreNeverDestroyed<T>")

    def test_namespace_scope_storage_found(self):
        code = ("static QoreNeverDestroyedLocal<std::mutex> a;\nstatic QoreNeverDestroyed<std::mutex> b;\n"
            "void f() {\n    static QoreNeverDestroyedLocal<std::mutex> c;\n}\n")
        self.assertEqual([(1, "static QoreNeverDestroyedLocal<std::mutex> a")],
            self.namespace_scope_local_storage(code))

    @staticmethod
    def namespace_scope_local_storage(code):
        """Returns the objects at namespace scope that are held in a QoreNeverDestroyedLocal"""
        if "QoreNeverDestroyedLocal<" not in code:
            return []
        return [(line, decl) for line, decl in namespace_scope_objects(code)
            if re.search(r"\bQoreNeverDestroyedLocal<", decl)]

    @staticmethod
    def registers_destructor(decl):
        """Returns True if the static object in a function is held in a type with an (empty) destructor"""
        return bool(re.search(r"\bQoreNeverDestroyed<", decl))

    def test_registers_destructor(self):
        code = ("void f() {\n    static const QoreNeverDestroyed<std::string> a;\n"
            "    static QoreNeverDestroyedLocal<std::string> b;\n}\nclass C {\n"
            "    static QoreNeverDestroyed<std::string> c;\n};\nstatic QoreNeverDestroyed<std::string> d;\n")
        self.assertEqual(["static const QoreNeverDestroyed<std::string> a"],
            [decl for decl in self.statics(code) if self.registers_destructor(decl)])

    def test_never_destroyed(self):
        self.assertFalse(needs_review("static QoreNeverDestroyed<std::mutex> m"))
        self.assertFalse(needs_review("static QoreNeverDestroyedLocal<std::string> s(\" \")"))
        self.assertFalse(needs_review("static const QoreNeverDestroyed<std::unordered_set<std::string>> headers("
            "std::initializer_list<std::string>{\" \"})"))
        self.assertFalse(needs_review("static std::string& s = *new std::string(\"x\")"))
        self.assertFalse(needs_review("static const std::vector<int>& v = *new std::vector<int>{1, 2}"))
        self.assertFalse(needs_review("static std::set<name_vec_t>* lists = new std::set<name_vec_t>"))
        self.assertFalse(needs_review("static const QoreJITObjectLayout* layout = f().release()"))

    def test_constant_data(self):
        self.assertFalse(needs_review("static constexpr qore_type_t order[] = { NT_INT, NT_FLOAT, }"))
        self.assertFalse(needs_review("static constinit QoreEnvFlag f(\"X\")"))
        self.assertFalse(needs_review("static const char* const names[] = {\"a\"}"))
        self.assertFalse(needs_review("static std::atomic<size_t> seen{0}"))
        self.assertFalse(needs_review("static const bool b = check()"))
        self.assertFalse(needs_review("static auto fn = [] () -> uint64_t { return 0; }"))
        self.assertFalse(needs_review("constinit thread_local ParseStatementBlockScopeHelper* top = nullptr"))
        self.assertFalse(needs_review("static thread_local int64 count = 0"))

    def test_namespace_scope_declarators(self):
        # qore#8458: pointers, references to arrays, specifiers and types without a destructor
        self.assertFalse(needs_review("qore_program_private* parse_waits[MAX_QORE_THREADS]"))
        self.assertFalse(needs_review("static void (*real_free)(void*) = nullptr"))
        self.assertFalse(needs_review("ConstantValueLock (&constant_value_locks)[ConstantValueLockCount] = s.value"))
        self.assertFalse(needs_review("DLLLOCAL bool threads_initialized = false"))
        self.assertFalse(needs_review("static pthread_once_t once = PTHREAD_ONCE_INIT"))
        self.assertFalse(needs_review("static std::once_flag once"))
        # libc++ destroys a std::mutex
        self.assertTrue(needs_review("static std::mutex m"))
        self.assertTrue(needs_review("std::shared_mutex lock"))
        self.assertTrue(needs_review("alignas(64) static Stripe stripes[64]"))
        # a function declaration with unnamed parameters is not an object
        self.assertEqual([], namespace_scope_objects("static void permute_args(int, int, int, char **);\n"))

    def test_asserted_trivially_destructible(self):
        code = ("struct Entry { const char* p; int n; };\n"
            "static_assert(std::is_trivially_destructible_v<Entry>, \"no destructor\");\n"
            "static_assert(std::is_trivially_destructible<ns::Kind>::value);\n"
            "// static_assert(std::is_trivially_destructible_v<Commented>);\n"
            "const char* s = \"static_assert(std::is_trivially_destructible_v<Quoted>)\";\n")
        types = trivially_destructible_types(code)
        self.assertEqual(frozenset({"Entry", "ns::Kind"}), types)
        self.assertFalse(needs_review("static thread_local Entry cache", types))
        self.assertFalse(needs_review("thread_local Entry cache[4][2]", types))
        self.assertFalse(needs_review("static const ns::Kind k = ns::Kind::A", types))
        # only the type asserted, not a template of it or another type
        self.assertTrue(needs_review("static thread_local Entry cache"))
        self.assertTrue(needs_review("static thread_local std::vector<Entry> v", types))
        self.assertTrue(needs_review("static thread_local Commented c", types))
        self.assertTrue(needs_review("static thread_local Quoted q", types))
        self.assertTrue(needs_review("static thread_local EntryList l", types))

    def test_standard_integer_typedefs(self):
        # no destructor (qore#8424: a thread_local ptrdiff_t was flagged)
        for t in ("ptrdiff_t", "std::ptrdiff_t", "size_t", "std::size_t", "ssize_t", "intptr_t", "uintptr_t",
                "std::uintptr_t", "intmax_t", "uintmax_t", "int8_t", "uint16_t", "std::int32_t", "uint64_t",
                "int_least32_t", "uint_fast64_t", "off_t", "time_t", "wchar_t", "char16_t", "char32_t", "qore_type_t",
                "qore_size_t", "qore_offset_t", "qore_classid_t", "qore_program_id_t"):
            self.assertFalse(needs_review("thread_local " + t + " offset = -1"), t)
            self.assertFalse(needs_review("static const " + t + " n = 0"), t)
        # a type that only starts with such a name is not one
        self.assertTrue(needs_review("thread_local size_t_holder h"))
        self.assertTrue(needs_review("thread_local std::size_t::other h"))
        self.assertTrue(needs_review("thread_local ptrdiff_tracker t"))
        self.assertTrue(needs_review("thread_local qore_size_type_holder h"))

    def test_anonymous_struct_member_pointer(self):
        # the pointer is a member of the type, not the declared object
        self.assertTrue(needs_review("static const struct { const char* name; std::string v; } table[] = {}"))

    def test_class_static_data_members(self):
        # qore#8518: out-of-line class static data members (including array references)
        code = ("opt_map_t ParseOptionMap::map;\n"
            "opt_map_t& ParseOptionMap::ref_map = storage.value;\n"
            "Shard (&Holder::shards)[16] = shards_storage.value;\n"
            "std::string AbstractQoreZoneInfo::loc;\n")
        objs = namespace_scope_objects(code)
        self.assertEqual([
            (1, "opt_map_t ParseOptionMap::map"),
            (2, "opt_map_t& ParseOptionMap::ref_map = storage.value"),
            (3, "Shard (&Holder::shards)[16] = shards_storage.value"),
            (4, "std::string AbstractQoreZoneInfo::loc"),
        ], objs)
        self.assertTrue(needs_review("opt_map_t ParseOptionMap::map"))
        self.assertFalse(needs_review("opt_map_t& ParseOptionMap::ref_map = storage.value"))
        self.assertFalse(needs_review("Shard (&Holder::shards)[16] = shards_storage.value"))
        self.assertTrue(needs_review("std::string AbstractQoreZoneInfo::loc"))
        self.assertTrue(needs_review("std::mutex ThreadPool::wait_graph_mx"))
        self.assertFalse(needs_review("std::mutex& ThreadPool::wait_graph_mx = mx_storage.value"))

    def test_destructible(self):
        # destroyed before the static objects by the thread that calls exit()
        self.assertTrue(needs_review("static thread_local std::string tls"))
        self.assertTrue(needs_review("thread_local std::vector<std::vector<effect_t>> effects"))
        # constant initialization does not mean that there is no destructor
        self.assertTrue(needs_review("constinit thread_local std::string s"))
        self.assertTrue(needs_review("static QoreThreadLock lck"))
        self.assertTrue(needs_review("static std::unique_ptr<QoreJITObjectLayout> layout = f()"))
        self.assertTrue(needs_review("static const std::unordered_map<const A*, B> no_callees"))
        self.assertTrue(needs_review("static const Target target = []() { Target t"))


if __name__ == "__main__":
    unittest.main()
