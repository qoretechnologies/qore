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
shared values, statement blocks) for function-local statics and for thread-local objects in any scope, and fail for each
one that is not trivially destructible: a static object that code can use at exit is bound to an object that is never
destroyed (static T& x = *new T(...); or a pointer), a thread-local one is a pointer to an object that a scope owns (an
intrusive stack of RAII helpers) or is held by QoreTeardownSafeTls (include/qore/intern/QoreTeardownSafeTls.h,
qore#8448), and constant data has a type without a destructor (constexpr, scalars, arrays of them, std::atomic). An
object of a type that the scan cannot judge, but that has no destructor, is accepted when its file asserts it
(static_assert(std::is_trivially_destructible_v<T>), which the compiler checks), or is listed in
teardown-statics-allowlist.txt next to this file with the reason, as is a known case with the issue that tracks it.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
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

#! the types of statics that have no destructor
TRIVIAL_TYPE = re.compile(
    r"^(?:const\s+)?(?:volatile\s+)?"
    r"(?:bool|char|wchar_t|char(?:8|16|32)_t|signed|unsigned|short|int|int64|long|float|double|ssize_t|off_t|time_t"
    # the standard integer typedefs, also with std::
    r"|(?:std::)?(?:size_t|ptrdiff_t|u?intptr_t|u?intmax_t|u?int(?:_least|_fast)?(?:8|16|32|64)_t)"
    # Qore's scalar typedefs (include/qore/common.h)
    r"|qore_(?:type|size|offset|classid|program_id)_t|std::atomic<[^;=]*>|QoreEnvFlag|QoreLazyValue\w*)(?![\w:])")

#! a declaration whose name is a pointer or a reference: what it points to is not destroyed by its end
POINTER_OR_REFERENCE = re.compile(r"[*&]\s*(?:const\s+)?[A-Za-z_]\w*\s*(?:=|\(|\{|$)")

#! an assertion that a type has no destructor: static_assert(std::is_trivially_destructible_v<T>, ...) or
#! static_assert(std::is_trivially_destructible<T>::value, ...)
TRIVIALLY_DESTRUCTIBLE_ASSERT = re.compile(
    r"\bstatic_assert\s*\(\s*std::is_trivially_destructible"
    r"(?:_v\s*<\s*([A-Za-z_][\w:]*)\s*>|\s*<\s*([A-Za-z_][\w:]*)\s*>\s*::\s*value)")

#! scopes that are not function bodies
NON_FUNCTION_SCOPE = re.compile(r"\b(?:class|struct|union|namespace|enum)\b")


def strip_comments_and_strings(text):
    """Returns the C/C++ source with its comments and the contents of its string and character literals replaced by
    spaces; line breaks are kept, so that line numbers stay the same"""
    out = []
    i = 0
    n = len(text)
    while i < n:
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif text[i] in "\"'" and not (i and (text[i - 1].isalnum() or text[i - 1] == "_") and text[i] == "'"):
            q = text[i]
            j = i + 1
            while j < n and text[j] != q and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(q + re.sub(r"[^\n]", " ", text[i + 1:j - 1]) + (q if j - i > 1 else ""))
            i = j
        else:
            out.append(text[i])
            i += 1
    # preprocessor directives (with their continuation lines) are not part of declarations
    return re.sub(r"(?m)^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", lambda m: re.sub(r"[^\n]", " ", m.group(0)), "".join(out))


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


def function_local_statics(text):
    """Returns (line, declaration) for each static declared in a function body of the source"""
    s = strip_comments_and_strings(text)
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


def thread_locals(text):
    """Returns (line, declaration) for each thread-local object defined in the source, in any scope"""
    s = strip_comments_and_strings(text)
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
    rest = re.sub(r"^(?:(?:static|inline|constinit|thread_local)\s+)*", "", decl)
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

    def test_allowlist_entries_exist(self):
        found = scan()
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

    def test_never_destroyed(self):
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
