#!/usr/bin/env python3
"""The mutexes of the library are ones that a child created with fork() can use.

A thread of the parent can hold the internal mutex of a smart lock (AbstractSmartLock::asl_lock), of a queue
(qore_queue_private::l) or of a channel (QoreChannel::lck) when another thread calls fork(); it is then never released
in the child.  The guards qore_smart_lock_guard, qore_queue_private::Locker and QoreChannel::Locker make the object one
of the new process before they take the mutex, and the accounting of stream data returns before it takes its mutex
(qore#9941, design/fork-handlers.md, "What the child repairs"): code that takes the mutex in another way hangs in such a
child.  A function-local static with an initializer that runs is a hang of the same kind (the guard of the C++ runtime,
"One-time initialization" there), so the code that runs calls has none for its constants.

A process-wide mutex has a fork handler that acquires it before fork() or makes it new in the child.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

# where asl_lock may be named: its declaration and the waits, which get it held, and the guard and the renewal
ASL_LOCK_FILES = {
    "include/qore/AbstractSmartLock.h": re.compile(
        r"mutable QoreThreadLock asl_lock;|->wait\(&asl_lock|cond\.wait\(&asl_lock"),
    "include/qore/intern/VLock.h": re.compile(r"return &l->asl_lock;"),
    "lib/AbstractSmartLock.cpp": re.compile(r"l->asl_lock\.(trylock|unlock|reinitAfterFork)\(\)"),
    "lib/VLock.cpp": re.compile(r"cond\.wait\w*\(&asl->asl_lock"),
}

# a mutex of the queue taken without qore_queue_private::Locker
QUEUE_LOCK = re.compile(r"\b(?:AutoLocker|SafeLocker|QoreSafe\w*Locker)\s+\w+\s*\(\s*&?(?:\w+(?:->|\.))?l\b|"
    r"\bl\.(?:lock|trylock)\(")

# the only uses of the mutex of a channel: its declaration, the guard, the waits, which get it held, and the values
# visitor and the renewal; HttpClientProgressWait::wait() gets the mutex held too, and returns with it held
CHANNEL_LOCK_USES = re.compile(r"mutable QoreThreadLock lck;|return &c\.lck;|_cond\.waitWithInterrupt\(&lck, wait_ms|"
    r"\bpw\.wait\(lck, recv_cond,")
CHANNEL_LOCK_FUNCTIONS = {
    "renew": re.compile(r"\blck\.(?:trylock|unlock|reinitAfterFork)\(\)"),
    "getValuesForCheck": re.compile(r"QorePollOperationValueLock l\(lck\)"),
}

# the constants of calls: a function-local static of a type that is constructed when it is first reached
CALL_FILES = ("lib/JITRuntime.cpp", "lib/QoreIRInterpreter.cpp", "lib/Function.cpp", "lib/thread.cpp")
CALL_STATIC = re.compile(r"^\s+static\s+(?:const\s+)?(?:std::(?:string|vector<[^;=]*>)\s*&?|QoreParseOptions|"
    r"QoreNeverDestroyed<std::(?:string|vector)[^;=]*>)\s*\w+\s*[=({;]")


def code_lines(text):
    """the lines without comments, with their numbers"""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group().count("\n"), text, flags=re.S)
    for number, line in enumerate(text.split("\n"), 1):
        yield number, re.sub(r"//.*", "", line)


def asl_lock_errors(name, text):
    allowed = ASL_LOCK_FILES.get(name)
    return [f"{name}:{number}: {line.strip()}" for number, line in code_lines(text)
        if re.search(r"\basl_lock\b", line) and not (allowed and allowed.search(line))]


def queue_lock_errors(name, text):
    """scanMembers() only tries the lock, after enter(); renew() makes it new"""
    errors = []
    function = ""
    entered = False
    for number, line in code_lines(text):
        if m := re.match(r"\S.*\bqore_queue_private::(\w+)\(", line):
            function = m.group(1)
            entered = False
        if re.search(r"\benter\(\);", line):
            entered = True
        if QUEUE_LOCK.search(line) and function != "renew" and not (function == "scanMembers" and entered):
            errors.append(f"{name}:{number}: {line.strip()}")
    return errors


def relock_errors(name, text):
    """a lock taken again after code ran without it, which can have called fork(): enter() comes directly before it"""
    errors = []
    before = ""
    for number, line in code_lines(text):
        if re.search(r"\b\w+\.lock\(\);", line) and before != "enter();":
            errors.append(f"{name}:{number}: {line.strip()}")
        before = line.strip() or before
    return errors


def channel_lock_errors(name, text):
    """getValuesForCheck() only tries the lock, after enter(); renew() makes it new"""
    errors = []
    function = ""
    entered = False
    for number, line in code_lines(text):
        if m := re.match(r"\S.*\bQoreChannel::(\w+)\(", line):
            function = m.group(1)
            entered = False
        if re.search(r"\benter\(\);", line):
            entered = True
        if not re.search(r"\blck\b", line) or CHANNEL_LOCK_USES.search(line):
            continue
        allowed = CHANNEL_LOCK_FUNCTIONS.get(function)
        if not (allowed and allowed.search(line) and (function == "renew" or entered)):
            errors.append(f"{name}:{number}: {line.strip()}")
    return errors


def accounting_lock_errors(name, text):
    """a function of the accounting of stream data that takes the mutex without the check of the process

    The functions named ...Locked() are called with the mutex held, and those that others call after their own check
    are named here."""
    errors = []
    function = ""
    checked = False
    for number, line in code_lines(text):
        if m := re.match(r"(?:    (?:DLLLOCAL )?(?:\S.*[ *&])?|\S.*\w+::)(~?\w+)\([^;]*\)[\w ]*\{$", line):
            function = m.group(1)
            checked = False
        if "isInherited()" in line:
            checked = True
        if re.search(r"\block_guard<std::mutex>", line) and not checked and function not in ("wakeIo", "retry"):
            errors.append(f"{name}:{number}: {function}(): {line.strip()}")
    return errors


def call_static_errors(name, text):
    return [f"{name}:{number}: {line.strip()}" for number, line in code_lines(text) if CALL_STATIC.match(line)]


# a process-wide mutex: an object at namespace scope, or a member of a structure that the process has once
PROCESS_MUTEX = re.compile(r"^(?:static |inline |DLLLOCAL )*(?:QoreNeverDestroyed<)?"
    r"(?:std::(?:shared_|recursive_)?mutex|QoreThreadLock)>? (\w+)(?:;|\{|\()", re.M)
MUTEX_STRUCT = re.compile(r"^(?:struct|class) (?:alignas\(\d+\) )?(\w+)[^;{]*\{(.*?)\n\};", re.S | re.M)
MUTEX_MEMBER = re.compile(r"^    (?:mutable )?(?:std::(?:shared_|recursive_)?mutex|QoreThreadLock) \w+", re.M)

# the process-wide mutexes whose handler does not name them, with the name of the handler, and those that have none
OTHER_PROCESS_MUTEXES = {
    "lib/QoreAOT.cpp:aot_json_diag_lock_storage": None,  # only in qcc
    # only on systems without the reentrant functions of the C library ("What is not covered")
    "lib/QoreLib.cpp:lck_localtime_storage": None,
    "lib/QoreLib.cpp:lck_gmtime_storage": None,
    "lib/QoreLib.cpp:lck_passwd_storage": None,
    "lib/QoreLib.cpp:lck_group_storage": None,
    "lib/ql_debug.cpp:UtCloseNotifyGate": None,  # of one unit test
    "lib/QoreClass.cpp:AncestryRegistry": "class_ancestry_registry",
    "lib/QoreClass.cpp:DataRegistry": "class_data_registry",
    "lib/QoreForkHandlers.cpp:QoreStdStreamState": "std_streams",
    "lib/QoreObject.cpp:QoreRegisteredStorePinStripe": "registered_store_pins",
    "lib/QoreProgram.cpp:parse_wait_lock_storage": "program_registry",
    "lib/QoreSandboxManager.cpp:QoreEnclosingCancelCallbacks": "sandbox_enclosing_cancel_callbacks",
    "lib/QoreSandboxManager.cpp:QoreOsThreadTable": "sandbox_os_threads",
    "lib/charset.cpp:QoreEncodingManager_mutex_storage": "encodings",
    "lib/thread.cpp:QoreCondWaker": "cond_waker",
    "lib/thread.cpp:QoreExitAdmission": "exit_admission",
    "lib/thread.cpp:QoreFastEntryRegistry": "fast_program_entries",
    "lib/thread.cpp:QoreProcessEndCallbacks": "process_end_callbacks",
    "lib/thread.cpp:ThreadLocalVarRegistry": "thread_local_vars",
}


def ordinary_code(text):
    """the code that is not only of debug builds: the holds of tests are left out"""
    lines = []
    debug = []
    for line in re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group().count("\n"), text, flags=re.S).split("\n"):
        line = re.sub(r"//.*", "", line)
        if m := re.match(r"\s*#\s*(ifdef|ifndef|if|else|elif|endif)\b\s*(.*)", line):
            directive, condition = m.groups()
            if directive in ("ifdef", "ifndef", "if"):
                debug.append(directive == "ifdef" and condition.strip() == "DEBUG")
            elif directive == "else" and debug:
                debug[-1] = False
            elif directive == "endif" and debug:
                debug.pop()
            line = ""
        lines.append("" if any(debug) else line)
    return "\n".join(lines)


def process_mutexes_without_handler(text):
    code = ordinary_code(text)
    handlers = "\n".join(re.findall(r"\bclass \w+[^;{]*: public (?:QoreFork|CollectorFork)\w+ \{.*?\n\};", code, re.S)
        + re.findall(r"(?:QoreFork|CollectorFork)(?:StdMutex|SharedMutex|ThreadLock)\b[^;]*;", code))
    names = []
    for m in PROCESS_MUTEX.finditer(code):
        name = m.group(1)
        if not re.search(rf"\b{name.replace('_storage', '')}(?:_storage)?\b", handlers):
            names.append(name)
    for m in MUTEX_STRUCT.finditer(code):
        name, body = m.groups()
        if MUTEX_MEMBER.search(body) and "QoreFork" not in body and re.search(
                rf"static {name}\s*\*\s*\w+ = new {name}\b|QoreNeverDestroyed<{name}>"
                rf"|^(?:static )?{name} \w+;|^\s+static {name} \w+;", code, re.M):
            names.append(name)
    return names


FORK_HANDLER = re.compile(r"\b(?:QoreFork|CollectorFork)(?:StdMutex|SharedMutex|ThreadLock)\b>?(?: \w+)?[({]"
    r"(\*?[\w.>()-]+?),\s[^;\"]*?\"(\w+)\"")
ENCLOSING_TYPE = re.compile(r"^(?:struct|class) (?:alignas\(\d+\) )?(\w+)[^;{]*\{(?:(?!^\}).*\n)*?(?=^\};)", re.M)


def fork_handlers(text):
    """the fork handlers of the process-wide mutexes: a list of (mutex, name of the handler)

    A mutex is named by its type and member, also if the handler reaches it through a function or a parameter, or else
    by the name of the object."""
    code = ordinary_code(text)
    types = [(m.start(), m.end(), m.group(1)) for m in ENCLOSING_TYPE.finditer(code)]
    handlers = []
    for m in FORK_HANDLER.finditer(code):
        mutex, name = m.groups()
        mutex = mutex.lstrip("*").replace("_storage.value", "").replace("_storage", "")
        scope = next((t for start, end, t in types if start <= m.start() < end), None)
        if access := re.fullmatch(r"(\w+)(\(\))?(?:\.|->)(\w+)", mutex):
            obj, call, member = access.groups()
            decl = (rf"\b(\w+)\s*[&*]\s*{obj}\(\)" if call
                else rf"\b(\w+)>?\s*[&*]?\s*{obj}\b(?=[;,)({{])")
            before = [d for d in re.finditer(decl, code) if call or d.start() < m.start()]
            before = [d for d in before if d.group(1) not in ("return", "new")]
            mutex = f"{before[-1].group(1) if before else obj}.{member}"
        elif scope:
            mutex = f"{scope}.{mutex}"
        handlers.append((mutex, name))
    return handlers


def repeated_handlers(handlers):
    """the mutexes and the names that more than one handler has: fork() would lock such a mutex twice"""
    return sorted({key for index in (0, 1) for key in (h[index] for h in handlers)
        if sum(h[index] == key for h in handlers) > 1})


def sources():
    for directory, patterns in (("lib", ("*.cpp", "*.qpp", "*.h")), ("include", ("*.h",)),
            ("modules", ("*.cpp", "*.qpp", "*.h"))):
        for pattern in patterns:
            yield from sorted((ROOT / directory).rglob(pattern))


class ForkObjectMutexes(unittest.TestCase):
    def test_smart_lock_mutex(self):
        errors = []
        seen = set()
        for path in sources():
            text = path.read_text(encoding="utf-8", errors="replace")
            if "asl_lock" in text:
                name = path.relative_to(ROOT).as_posix()
                seen.add(name)
                errors += asl_lock_errors(name, text)
        self.assertEqual([], errors, "take the mutex with qore_smart_lock_guard")
        self.assertLessEqual(set(ASL_LOCK_FILES), seen, "files that no longer name the mutex")

    def test_queue_mutex(self):
        errors = []
        for name in ("lib/QoreQueue.cpp", "include/qore/intern/QoreQueueIntern.h"):
            text = (ROOT / name).read_text(encoding="utf-8")
            self.assertIn("Locker", text)
            errors += queue_lock_errors(name, text) + relock_errors(name, text)
        self.assertEqual([], errors, "take the mutex with qore_queue_private::Locker")

    def test_channel_mutex(self):
        errors = []
        for name in ("lib/QC_Channel.qpp", "include/qore/intern/QoreChannel.h"):
            text = (ROOT / name).read_text(encoding="utf-8")
            self.assertRegex(text, r"\blck\b")
            errors += channel_lock_errors(name, text) + relock_errors(name, text)
        self.assertEqual([], errors, "take the mutex with QoreChannel::Locker")

    def test_stream_accounting_mutexes(self):
        name = "include/qore/intern/HttpStreamConsumeHook.h"
        text = (ROOT / name).read_text(encoding="utf-8")
        self.assertEqual(4, len(re.findall(r"std::mutex m;", text)))
        self.assertEqual(4, len(re.findall(r"private HttpStreamAccountingProcess \{", text)))
        errors = accounting_lock_errors(name, text)
        # the functions of these classes are in this part of the file
        text = (ROOT / "lib/Http2Session.cpp").read_text(encoding="utf-8")
        text = "\n".join(re.findall(r"^\S[^\n]* (?:HttpStreamAdvanceBudget|QueueItemConsumeHook)::.*?^\}", text,
            re.S | re.M))
        self.assertGreater(len(re.findall(r"\block_guard<std::mutex>", text)), 8)
        errors += accounting_lock_errors("lib/Http2Session.cpp (part)", text)
        self.assertEqual([], errors, "return first if isInherited()")

    def test_constants_of_calls(self):
        errors = []
        for name in CALL_FILES:
            errors += call_static_errors(name, (ROOT / name).read_text(encoding="utf-8"))
        self.assertEqual([], errors, "a constant of a call is an object at namespace scope or has a constexpr type")

    def test_process_wide_mutexes(self):
        found = {}
        for path in sorted([*(ROOT / "lib").glob("*.cpp"), *(ROOT / "lib").glob("*.qpp")]):
            text = path.read_text(encoding="utf-8", errors="replace")
            for name in process_mutexes_without_handler(text):
                found[f"{path.relative_to(ROOT).as_posix()}:{name}"] = text
        self.assertEqual([], sorted(set(found) - set(OTHER_PROCESS_MUTEXES)),
            "a process-wide mutex needs a fork handler (design/fork-handlers.md, \"Lock order\")")
        for name, text in found.items():
            if handler := OTHER_PROCESS_MUTEXES[name]:
                self.assertIn(f'"{handler}"', text, name)
        self.assertEqual([], sorted(set(OTHER_PROCESS_MUTEXES) - set(found)), "entries that are no longer needed")

    def test_one_handler(self):
        handlers = []
        errors = []
        for path in sorted([*(ROOT / "lib").glob("*.cpp"), *(ROOT / "lib").glob("*.qpp"),
                *(ROOT / "include").rglob("*.h")]):
            found = fork_handlers(path.read_text(encoding="utf-8", errors="replace"))
            errors += [f"{path.relative_to(ROOT).as_posix()}: {key}" for key in repeated_handlers(found)]
            handlers += [name for _, name in found]
        # guards the search itself
        self.assertGreater(len(handlers), 50)
        for name in ("url_parse_warnings", "process_end_callbacks", "scan_waits"):
            self.assertIn(name, handlers)
        errors += sorted({name for name in handlers if handlers.count(name) > 1})
        self.assertEqual([], errors, "a mutex has one fork handler, and each handler has a name of its own")

    def test_one_handler_detection(self):
        member = 'struct T {\n    std::mutex m;\n    QoreForkStdMutex h{m, QFLR_LEAF, "t"};\n};\n'
        access = "T& get_t() {\n    static T* t = new T;\n    return *t;\n}\n"
        derived = ("class T {\npublic:\n    std::mutex m;\n    class H : public QoreForkStdMutex {\n    public:\n"
            '        explicit H(T& t) : QoreForkStdMutex(t.m, QFLR_LEAF, "t") {\n        }\n    };\n};\n')
        for text, repeated in (
            (member + access, []),
            (derived + access, []),
            # the same mutex, under a name of its own
            (member + access + 'QoreNeverDestroyed<QoreForkStdMutex> h2(get_t().m, QFLR_LEAF,\n    "t2");\n', ["T.m"]),
            (derived + access + 'QoreForkStdMutex h2(get_t().m, QFLR_LEAF, "t2");\n', ["T.m"]),
            ("T* get_t() {\n}\n" + member + 'QoreForkStdMutex h2(get_t()->m, QFLR_LEAF, "t2");\n', ["T.m"]),
            ("T* get_t() {\n}\n" + member + 'QoreForkStdMutex h2(get_t()->m,\n    QFLR_LEAF, "t2");\n', ["T.m"]),
            ('std::mutex a;\nQoreForkStdMutex h(a, QFLR_LEAF, "a");\nQoreForkStdMutex i(a, QFLR_LEAF, "b");\n', ["a"]),
            # two mutexes under one name
            ('std::mutex a;\nstd::mutex b;\nQoreForkStdMutex h(a, QFLR_LEAF, "a");\n'
                'QoreForkStdMutex i(b, QFLR_LEAF, "a");\n', ["a"]),
            (member + member.replace("struct T", "struct U").replace('"t"', '"u"'), []),
        ):
            self.assertEqual(repeated, repeated_handlers(fork_handlers(text)), text)

    def test_process_wide_detection(self):
        for text, names in (
            ("static QoreNeverDestroyed<std::mutex> a_storage;\n", ["a_storage"]),
            ("std::mutex a;\n", ["a"]),
            ("std::mutex a;\nQoreForkStdMutex h(a, QFLR_LEAF, \"a\");\n", []),
            ("std::mutex a;\nQoreForkStdMutex h(ab, QFLR_LEAF, \"ab\");\n", ["a"]),
            ("#ifdef DEBUG\nstd::mutex a;\n#endif\n", []),
            ("#ifdef DEBUG\n#else\nstd::mutex a;\n#endif\n", ["a"]),
            ("struct T {\n    std::mutex m;\n};\nT& f() {\n    static T* t = new T;\n}\n", ["T"]),
            ("struct T {\n    std::mutex m;\n};\nQoreNeverDestroyed<T> t;\n", ["T"]),
            ("struct T {\n    std::mutex m;\n    QoreForkStdMutex h{m, 1, \"t\"};\n};\nQoreNeverDestroyed<T> t;\n", []),
            ("struct T {\n    std::mutex m;\n};\nT* make() {\n    return new T;\n}\n", []),
        ):
            self.assertEqual(names, process_mutexes_without_handler(text), text)

    def test_detection(self):
        self.assertTrue(asl_lock_errors("lib/RWLock.cpp", "    AutoLocker al(&asl_lock);\n"))
        self.assertTrue(asl_lock_errors("include/qore/AbstractSmartLock.h", "        AutoLocker al(&asl_lock);\n"))
        self.assertEqual([], asl_lock_errors("lib/RWLock.cpp", "    // asl_lock is held\n"))
        self.assertTrue(queue_lock_errors("q", "int qore_queue_private::size() {\n    AutoLocker al(l);\n"))
        self.assertTrue(queue_lock_errors("q", "int qore_queue_private::size() {\n    SafeLocker sl(&orig.l);\n"))
        self.assertTrue(queue_lock_errors("q",
            "bool qore_queue_private::scanMembers(X& x) {\n    if (l.trylock()) {\n"))
        self.assertEqual([], queue_lock_errors("q",
            "bool qore_queue_private::scanMembers(X& x) {\n    enter();\n    if (l.trylock()) {\n"))
        self.assertEqual([], queue_lock_errors("q", "int qore_queue_private::size() {\n    Locker al(*this);\n"))
        for text, bad in (
            ("    DLLLOCAL int size() const {\n        AutoLocker al(&lck);\n", True),
            ("    DLLLOCAL int size() const {\n        Locker al(*this);\n", False),
            ("int QoreChannel::getValuesForCheck(L& v) const {\n    QorePollOperationValueLock l(lck);\n", True),
            ("int QoreChannel::getValuesForCheck(L& v) const {\n    enter();\n    QorePollOperationValueLock l(lck);\n",
                False),
            ("void QoreChannel::renew() noexcept {\n    if (!lck.trylock()) {\n", False),
            ("void QoreChannel::other() {\n    if (!lck.trylock()) {\n", True),
            ("        return pw.wait(lck, recv_cond, xsink, [this]() { return closed; });\n", False),
            ("        return pw.wait(lck);\n", True),
        ):
            self.assertEqual(bad, bool(channel_lock_errors("c", text)), text)
        self.assertTrue(relock_errors("c", "    sl.unlock();\n    f();\n    sl.lock();\n"))
        self.assertEqual([], relock_errors("c", "    f();\n    // why\n    enter();\n    sl.lock();\n"))
        lock = "        std::lock_guard<std::mutex> lg(m);\n"
        check = "        if (isInherited()) {\n            return;\n        }\n"
        for text, bad in (
            ("    DLLLOCAL void onDelivered(size_t bytes) {\n" + lock, True),
            ("    DLLLOCAL void onDelivered(size_t bytes) {\n" + check + lock, False),
            ("    DLLLOCAL void a() {\n" + check + lock + "    }\n    DLLLOCAL bool b() const {\n" + lock, True),
            ("    DLLLOCAL void a() override {\n" + lock, True),
            ("size_t QueueItemConsumeHook::measure(const QoreValue& v) const {\n" + lock, True),
            ("size_t QueueItemConsumeHook::measure(const QoreValue& v) const {\n" + check + lock, False),
        ):
            self.assertEqual(bad, bool(accounting_lock_errors("h", text)), text)
        for line in ("    static const std::string& name = *new std::string;",
                "        static const std::vector<LocalVar*>& v = *new std::vector<LocalVar*>;",
                "    static const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL)",
                "    static QoreNeverDestroyed<std::string> name;"):
            self.assertTrue(call_static_errors("c", line + "\n"), line)
        for line in ("static const std::string& name = name_storage.value;",
                "    const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL)",
                "    static constexpr const char* name = \"x\";"):
            self.assertEqual([], call_static_errors("c", line + "\n"), line)


if __name__ == "__main__":
    unittest.main()
