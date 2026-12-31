#!/usr/bin/env python3
"""The library code gives a logger to another object only through LoggerWrapper::setLoggerOf() (qore#9606)

An object of the library that holds a logger and gives it on to another object that it holds (a REST client to its REST
schema validator, a data provider to its REST client or child provider, ...) can be given that other object by
sandboxed code or a tenant, of a class of its own: its setLogger() then receives the logger that the host gives the
holder, before the owner check of LoggerWrapper::setLogger().  The holder therefore sets the logger of the other object
with LoggerWrapper::setLoggerOf(), which gives such an object the logger only in a RestrictedLogger
(LoggerWrapper::getLoggerForObject()) and evaluates the object once: a call such as
``member.setLogger(getLoggerForObject(logger, member))`` reads the member twice, and code that replaces the member in
between has the setLogger() of another object than the one checked called.

The check reads the .qm and .qc files of qlib, without their comments, string literals and regular expressions, and
fails:
- for each call of setLogger() on another object (``<expression>.setLogger(...)``; not a call of the method of a base
  class or of a static method, ``Class::setLogger(...)``, nor ``self.setLogger(...)``), unless ALLOWED lists it, in the
  function or method that makes it, with its reason;
- for each call with arguments of another method that is given a logger for the object (LOGGER_METHODS:
  ``postponeUpdateOptions()`` and ``startPollConnect()``) whose receiver is not a name or whose argument is not
  ``getLoggerForObject(<logger>, <receiver>)``; the name must be a local variable or a parameter, not a member, which
  the check cannot tell and the review of the change checks; a call without arguments gives no logger and is accepted;
- for each dynamic call of these methods with call_object_method() or call_object_method_args() and the name of the
  method as a string literal.

A call through the reflection API (``Method::call()`` and the like) is not seen; the library makes none.

It also fails for each setLogger() method of a class of qlib that inherits LoggerWrapper, also through other classes of
qlib, whose body does not call the setLogger() method of a base class (``<Class>::setLogger(...)``, which ends in the
owner check of LoggerWrapper::setLogger()) or LoggerWrapper::setLoggerAndGiveTo() unconditionally (at the top level of
its body) before it gives the logger to another object with setLoggerOf() or decides to with mayGiveLoggerTo()
(qore#9623), unless ALLOWED_OVERRIDES lists it with its reason: an override that leaves the base out skips the owner
check, and does not store the logger that the object itself and its child objects log with.  A class whose base
classes are not found in qlib (a builtin class) is not checked, nor a class of the same name as another one, whose
base classes are joined.

It also fails for each setLogger() method of a class of qlib that holds an asynchronous REST client (a member of the
class RestClientIo or of a class whose name ends in it, or a hash or list of such clients) and does not name the member
(qore#10242), unless ALLOWED_CLIENT_MEMBERS lists it with its reason: the client would not log with the logger of the
object.  Not seen, so the review of the change checks it:
- a class with such a member that has no setLogger() method of its own, also when it inherits the method of a base class
  that gives the logger only to the clients that the base class holds (test_provider_logger_forwarding.py checks the
  classes of the data provider modules for this);
- a client in a member of another type (such as object);
- a client that is created on first use without the logger that the object has by then: only the member is looked for.
A class that is a REST client itself is not checked.

A logger that is given to another object in another way (an option of a constructor, a member assigned directly) is
not seen; such code also gives the logger with getLoggerForObject().

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

#: a call of a method on another object: the receiver is an expression that ends in a name or a closing bracket
CALL_RE = r"(?P<receiver>[\w.:\"']*[\w)\]}\"'])\s*\.\s*%s\s*\("
SET_LOGGER_RE = re.compile(CALL_RE % "setLogger")
#: the methods other than setLogger() that are given a logger for the object that they are called on; the list is
#: closed: a new public method that a subclass can override and that is given a logger (a LoggerInterface argument)
#: for the object that it is called on must be added here, or the check does not see the calls that give it the logger
LOGGER_METHODS = ("postponeUpdateOptions", "startPollConnect")
LOGGER_METHOD_RES = {m: re.compile(CALL_RE % m) for m in LOGGER_METHODS}
#: a call of setLoggerOf() (also qualified)
SET_OBJECT_LOGGER_RE = re.compile(r"(?<![\w.])(?:(?:Logger::)?LoggerWrapper::)?setLoggerOf\s*\(")
#: the argument of a call of a method in LOGGER_METHODS that the check accepts: a call of getLoggerForObject() (also
#: qualified) whose last argument is the receiver
FORWARD_RE = re.compile(r"^(?:(?:Logger::)?LoggerWrapper::)?getLoggerForObject\s*\((?P<args>.*)\)$", re.S)

#: a member of an asynchronous REST client class, or a hash or list of such clients: the declaration at the start of a
#: line
CLIENT_MEMBER_RE = re.compile(r"(?m)^[ \t]*(?:transient\s+)?\*?"
    r"(?:(?:\w+::)*\w*RestClientIo|(?:hash<\s*string\s*,|(?:soft)?list<)\s*\*?(?:\w+::)*\w*RestClientIo\s*>)"
    r"\s+(?P<name>\w+)\s*[;=]")
#: the start of a block of member declarations: the text before its opening bracket
MEMBER_BLOCK_RE = re.compile(r"(?:^|[\s;}])(?:public|private(?::internal|:hierarchy)?)\s*$")

#: calls of setLogger() on another object that the check accepts: (file relative to qlib, the function or method that
#: makes the call, the call without white space) -> reason
ALLOWED = {
    ("Logger.qm", "setLoggerOf", "obj.setLogger(l)"):
        "LoggerWrapper::setLoggerOf() itself (l = LoggerWrapper::getLoggerForObject(logger, obj))",
}

#: setLogger() methods of classes that inherit LoggerWrapper that do not call the method of a base class: (file relative
#: to qlib, class) -> reason
ALLOWED_OVERRIDES = {
    ("HttpClientIo/HttpClientConnectionManager.qc", "HttpClientLogMasker"):
        "always refuses: the logger of the masking logger of a connection manager is set only by the manager",
    ("HttpClientIo/HttpClientConnectionManager.qc", "HttpClientDeferringLogger"):
        "always refuses: the logger of the deferring logger of a connection manager is its masking logger",
}

#: members with a REST client that setLogger() does not give the logger: (file relative to qlib, class, member) ->
#: reason
ALLOWED_CLIENT_MEMBERS = {
    ("GoogleDocumentAiDataProvider/GoogleDocumentAiDataProviderCommon.qc", "GoogleDocumentAiDataProviderCommon",
            "source_rest"):
        "kept only to keep the connection manager of the client that was given open; requests go through rest",
}

#: a class declaration: its name, and the list of its base classes
CLASS_RE = re.compile(r"(?<![\w:])class\s+(?P<name>\w+)\s*(?:inherits\s+(?P<bases>[^{;]*))?\{")
#: the definition of a setLogger() method (not a call: a declaration whose parameter list is followed by its body)
SET_LOGGER_DEF_RE = re.compile(r"(?m)^[ \t]*(?:(?:public|private(?::internal|:hierarchy)?|synchronized|final|nothing)"
    r"\s+)*setLogger\s*\([^()]*\)\s*\{")
#: a call of the setLogger() method of a base class, or of LoggerWrapper::setLoggerAndGiveTo(), which makes the owner
#: check and stores the logger after it gives it to the objects that it is given
BASE_SET_LOGGER_RE = re.compile(r"(?<![\w.:])(?:\w+::)+(?:setLogger|setLoggerAndGiveTo)\s*\(")
#: a call of LoggerWrapper::setLoggerAndGiveTo(), which gives the logger to the objects that it is given
GIVE_AND_SET_RE = re.compile(r"(?<![\w.])(?:(?:Logger::)?LoggerWrapper::)?setLoggerAndGiveTo\s*\(")
#: a call that gives the logger to another object, or decides whether to
GIVE_RE = re.compile(r"(?<![\w.])(?:(?:Logger::)?LoggerWrapper::)?(?:setLoggerOf|mayGiveLoggerTo)\s*\(")
#: the declaration of a function or method before the brace that opens its body
FUNC_DECL_RE = re.compile(r"(?P<name>\w+)\s*\([^{};]*\)\s*(?::[^{};]*)?\s*$")
#: the keywords whose block is not a function's
BLOCK_KEYWORDS = {"if", "while", "for", "foreach", "switch", "catch", "try", "do", "else", "sub", "on_exit",
    "on_error", "on_success"}

#: a dynamic call of a method that a logger is given to (call_object_method(obj, "setLogger", logger) or
#: call_object_method_args())
METHOD_NAME_RE = re.compile(r"""\bcall_object_method(?:_args)?\s*\([^;]*?["'](?:setLogger|%s)["']"""
    % "|".join(LOGGER_METHODS))

#: the operators after which a regular expression follows
REGEX_OP_RE = re.compile(r"[=!]~\s*(?P<kind>s|x|tr)?(?=/)")


def strip_code(src, keep_strings=False):
    """Returns the source with comments and the contents of string literals (unless keep_strings is True) and regular
    expressions removed; lines are kept"""
    out = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if src.startswith("/*", i):
            end = src.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("\n" * src.count("\n", i, end))
            i = end
        elif c == "#":
            end = src.find("\n", i)
            i = n if end < 0 else end
        elif c in "\"'":
            j = i + 1
            while j < n and src[j] != c:
                if src[j] == "\\":
                    j += 1
                j += 1
            out.append(src[i:j + 1] if keep_strings else c + c + "\n" * src.count("\n", i, min(j + 1, n)))
            i = j + 1
        else:
            m = REGEX_OP_RE.match(src, i)
            if m:
                # the operator, then the regular expression: one part, two for a substitution or transliteration
                out.append(src[i:m.end()] + "//")
                j = m.end()
                for _ in range(2 if m.group("kind") in ("s", "tr") else 1):
                    j += 1
                    while j < n and src[j] != "/" and src[j] != "\n":
                        if src[j] == "\\" and j + 1 < n and src[j + 1] != "\n":
                            j += 1
                        j += 1
                    if j >= n or src[j] == "\n":
                        # not a regular expression on one line: keep the rest of the line as code
                        break
                i = j + 1 if j < n and src[j] == "/" else j
                continue
            out.append(c)
            i += 1
    return "".join(out)


def closing(text, start):
    """Returns the position of the parenthesis that closes the one before start, or -1"""
    depth = 1
    i = start
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if not depth:
                return i
        i += 1
    return -1


def split_args(text):
    """Returns the top-level arguments of an argument list"""
    args = []
    depth = 0
    cur = ""
    for c in text:
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if c == "," and not depth:
            args.append(cur.strip())
            cur = ""
        else:
            cur += c
    if cur.strip():
        args.append(cur.strip())
    return args


def forwards(arg, receiver):
    """Returns True if the argument gives the logger to the receiver with getLoggerForObject()"""
    m = FORWARD_RE.match(arg.strip())
    if not m:
        return False
    args = split_args(m.group("args"))
    return len(args) == 2 and re.sub(r"\s+", "", args[1]) == re.sub(r"\s+", "", receiver)


def other_object_calls(code, regex):
    """Yields the calls of the method on another object: (match, receiver); a call of a method of a base class or of
    a static method (``Class::setLogger(...)``) has no "." before the name of the method and is not matched"""
    for m in regex.finditer(code):
        receiver = m.group("receiver")
        if receiver == "self":
            continue
        yield m, receiver


def enclosing_function(code, pos):
    """Returns the name of the function or method whose body contains the position, or None"""
    depth = 0
    i = pos - 1
    while i >= 0:
        c = code[i]
        if c == "}":
            depth += 1
        elif c == "{":
            if depth:
                depth -= 1
            else:
                m = FUNC_DECL_RE.search(code, max(0, i - 400), i)
                if m and m.group("name") not in BLOCK_KEYWORDS:
                    return m.group("name")
        i -= 1
    return None


def call_text(code, m):
    """Returns the text of the call that starts at the match without white space, or None if it is not terminated"""
    end = closing(code, m.end())
    return None if end < 0 else re.sub(r"\s+", "", code[m.start("receiver"):end + 1])


def check_text(rel, text):
    """Returns the errors of the source of a file"""
    code = strip_code(text)
    errors = []
    for m, receiver in other_object_calls(code, SET_LOGGER_RE):
        if (rel, enclosing_function(code, m.start()), call_text(code, m)) in ALLOWED:
            continue
        line = code.count("\n", 0, m.start()) + 1
        end = closing(code, m.end())
        arg = " ".join(code[m.end():end].split()) if end >= 0 else "..."
        errors.append("%s:%d: %s.setLogger(%s) gives the logger to another object without "
            "LoggerWrapper::setLoggerOf(%s, %s)" % (rel, line, receiver, arg, receiver, arg or "<logger>"))
    for method, regex in LOGGER_METHOD_RES.items():
        for m, receiver in other_object_calls(code, regex):
            line = code.count("\n", 0, m.start()) + 1
            end = closing(code, m.end())
            if end < 0:
                errors.append("%s:%d: unterminated call of %s()" % (rel, line, method))
                continue
            arg = code[m.end():end]
            # a call without arguments gives no logger
            if not arg.strip() or (re.fullmatch(r"\w+", receiver) and forwards(arg, receiver)):
                continue
            errors.append("%s:%d: %s.%s(%s) gives the logger to another object without "
                "LoggerWrapper::getLoggerForObject(<logger>, <local variable>)" % (rel, line, receiver, method,
                " ".join(arg.split())))
    # the name of such a method as a string literal: a dynamic call, which the check cannot follow
    comments_only = strip_code(text, keep_strings=True)
    for m in METHOD_NAME_RE.finditer(comments_only):
        errors.append("%s:%d: %s is called dynamically; give the logger with LoggerWrapper::setLoggerOf() or "
            "LoggerWrapper::getLoggerForObject()" % (rel, comments_only.count("\n", 0, m.start()) + 1, m.group(0)))
    return errors


def class_bodies(code):
    """Yields the classes declared in the code: (name, [base class names without namespaces], body start, body end)"""
    for m in CLASS_RE.finditer(code):
        bases = []
        for b in (m.group("bases") or "").split(","):
            words = b.split()
            if words:
                # the access modifier, if any, then the name, possibly with namespaces
                bases.append(words[-1].split("::")[-1])
        end = closing(code, m.end())
        yield m.group("name"), bases, m.end(), len(code) if end < 0 else end


def check_client_members(rel, code):
    """Returns the errors of the setLogger() methods of the classes of a file that do not name an asynchronous REST
    client that the class holds"""
    errors = []
    for name, bases, start, end in class_bodies(code):
        body = code[start:end]
        m = next((m for m in SET_LOGGER_DEF_RE.finditer(body)
            if body.count("{", 0, m.start()) == body.count("}", 0, m.start())), None)
        # a client gives the logger to the copies of itself that it holds in its own way
        if not m or name.endswith("RestClientIo"):
            continue
        mend = closing(body, m.end())
        method = body[m.end():len(body) if mend < 0 else mend]
        for c in CLIENT_MEMBER_RE.finditer(body):
            member = c.group("name")
            # a member is declared in a block of the class's body (``private { ... }``), not in a method
            if (MEMBER_BLOCK_RE.search(body[:body.rfind("{", 0, c.start())])
                    and not re.search(r"(?<![\w.])(?:self\.)?%s\b" % member, method)
                    and (rel, name, member) not in ALLOWED_CLIENT_MEMBERS):
                errors.append("%s:%d: %s::setLogger() does not give the logger to the REST client that the member %s "
                    "holds (see LoggerWrapper::setLoggerAndGiveTo())" % (rel, code.count("\n", 0, start) + 1, name,
                    member))
    return errors


def check_overrides(sources):
    """Returns the errors of the setLogger() methods of the classes that inherit LoggerWrapper; sources: (file relative
    to qlib, code without comments and strings)"""
    classes = []
    parents = {}
    for rel, code in sources:
        for name, bases, start, end in class_bodies(code):
            classes.append((rel, code, name, start, end))
            parents.setdefault(name, set()).update(bases)
    wrappers = {"LoggerWrapper"}
    changed = True
    while changed:
        changed = False
        for name, bases in parents.items():
            if name not in wrappers and bases & wrappers:
                wrappers.add(name)
                changed = True
    errors = []
    for rel, code, name, start, end in classes:
        if name == "LoggerWrapper" or name not in wrappers:
            continue
        body = code[start:end]
        for m in SET_LOGGER_DEF_RE.finditer(body):
            # a method of this class: at the top level of the class's body
            if body.count("{", 0, m.start()) != body.count("}", 0, m.start()):
                continue
            mend = closing(body, m.end())
            method = body[m.end():len(body) if mend < 0 else mend]
            line = code.count("\n", 0, start + m.start()) + 1
            if (rel, name) in ALLOWED_OVERRIDES:
                continue
            # the base call must be made unconditionally: at the top level of the method's body, not in a block
            base = None
            for b in BASE_SET_LOGGER_RE.finditer(method):
                if method.count("{", 0, b.start()) == method.count("}", 0, b.start()):
                    base = b
                    break
            given = GIVE_RE.search(method)
            if not base:
                errors.append("%s:%d: %s::setLogger() does not call the setLogger() method of a base class (or "
                    "LoggerWrapper::setLoggerAndGiveTo()) unconditionally, which ends in the owner check of "
                    "LoggerWrapper::setLogger() and stores the logger" % (rel, line, name))
            elif given and given.start() < base.start():
                errors.append("%s:%d: %s::setLogger() gives the logger to another object before it calls the "
                    "setLogger() method of a base class (the owner check)" % (rel, line, name))
    return errors


def check_all():
    """Returns the errors of all qlib sources, and the number of calls of setLoggerOf() and setLoggerAndGiveTo()"""
    errors = []
    count = 0
    sources = []
    for path in sorted(QLIB.rglob("*.q[mc]")):
        rel = str(path.relative_to(QLIB))
        text = path.read_text(errors="replace")
        errors += check_text(rel, text)
        code = strip_code(text)
        errors += check_client_members(rel, code)
        count += len(SET_OBJECT_LOGGER_RE.findall(code)) + len(GIVE_AND_SET_RE.findall(code))
        sources.append((rel, code))
    errors += check_overrides(sources)
    return errors, count


class LoggerForwardersTest(unittest.TestCase):
    def test_qlib(self):
        errors, count = check_all()
        self.assertEqual([], errors, "\n" + "\n".join(errors))
        # the check must see the forwarders of qlib (90 since the validators of REST clients and handlers get the logger
        # in a view of the client or handler, with getLoggerForObject(), and not with setLoggerOf(); qore#6947)
        self.assertGreater(count, 85)

    def test_allowed_exist(self):
        # every entry of ALLOWED is still a call in its function in its file
        for (rel, func, call) in ALLOWED:
            code = strip_code((QLIB / rel).read_text(errors="replace"))
            calls = [(enclosing_function(code, m.start()), call_text(code, m))
                for m, r in other_object_calls(code, SET_LOGGER_RE)]
            self.assertEqual(1, calls.count((func, call)), (rel, func, call))

    def test_detects(self):
        bare = (
            "    rest.setLogger(logger);\n",
            "    self.validator.setLogger(log_masker ?? logger);\n",
            "    cast<RestClient>(rc).setLogger(logger);\n",
            "    clients[0].setLogger(logger);\n",
            "    rest.setLogger(\n        logger);\n",
            # the helper that decides, but the receiver is read twice
            "    rest.setLogger(Logger::LoggerWrapper::getLoggerForObject(logger, rest));\n",
            "    validator.setLogger(LoggerWrapper::getLoggerForObject(logger, validator));\n",
            "    rest.setLogger(LoggerWrapper::getLoggerForCaller(logger, NOTHING));\n",
            # code after a regular expression or a single-quoted string is still code
            "    if (s =~ /\"/) { rest.setLogger(logger); }\n",
            "    if (s =~ s/#/x/) { rest.setLogger(logger); }\n",
            "    string s = '\"'; rest.setLogger(logger); string t = '\"';\n",
            # a method that is given a logger for its object
            "    rc.postponeUpdateOptions(logger);\n",
            "    rc.postponeUpdateOptions(LoggerWrapper::getLoggerForObject(logger, other));\n",
            "    self.rc.postponeUpdateOptions(LoggerWrapper::getLoggerForObject(logger, self.rc));\n",
            "    getClient().postponeUpdateOptions(LoggerWrapper::getLoggerForObject(logger, getClient()));\n",
            "    conn.startPollConnect(getLogger());\n",
            # receivers with a namespace, a hash key or a quoted member name
            "    Ns::client.setLogger(logger);\n",
            "    obj.\"v\".setLogger(logger);\n",
            "    opts{\"validator\"}.setLogger(logger);\n",
            # a dynamic call
            "    call_object_method(v, \"setLogger\", logger);\n",
            "    call_object_method_args(c, 'startPollConnect', (logger,));\n",
            "    call_object_method(f(a, b), \"setLogger\", logger);\n",
            # the Logger.qm exception is only for its own file and its own call
            "    obj.setLogger(logger);\n",
            "    obj.setLogger(l);\n",
            "    obj.setLogger(LoggerWrapper::getLoggerForObject(logger, obj));\n",
        )
        for src in bare:
            self.assertEqual(1, len(check_text("X.qc", src)), src)

    def test_accepts(self):
        good = (
            "    Logger::LoggerWrapper::setLoggerOf(rest, logger);\n",
            "    LoggerWrapper::setLoggerOf(self.validator, log_masker ?? logger);\n",
            "    setLoggerOf(sync_client, sync.getLogger());\n",
            "    rc.postponeUpdateOptions(Logger::LoggerWrapper::getLoggerForObject(ping_logger, rc));\n",
            "    rc.postponeUpdateOptions(LoggerWrapper::getLoggerForObject(logger,\n        rc));\n",
            # not another object
            "    LoggerWrapper::setLogger(logger);\n",
            "    Qore::AsyncIoController::setLogger(logger: logger);\n",
            "    self.setLogger(logger);\n",
            "    setLogger(logger);\n",
            "    postponeUpdateOptions(logger);\n",
            # comments, strings and regular expressions are not code
            "    # rest.setLogger(logger);\n",
            "    string s = \"rest.setLogger(logger)\";\n",
            "    string s = 'rest.setLogger(logger)';\n",
            "    /* rest.setLogger(logger); */\n",
            "    if (s =~ /rest.setLogger\\(/) {}\n",
            "    s =~ s/rest.setLogger\\(/x/g;\n",
        )
        for src in good:
            self.assertEqual([], check_text("X.qc", src), src)
        # setLoggerOf() itself, and no other call in its file, also not the same call in another function
        self.assertEqual([], check_text("Logger.qm",
            "    static setLoggerOf(*object obj, *LoggerInterface logger, *object holder) {\n"
            "        obj.setLogger(l);\n    }\n"))
        self.assertEqual(1, len(check_text("Logger.qm", "        obj.setLogger(l);\n")))
        self.assertEqual(1, len(check_text("Logger.qm",
            "    static other(*object obj) {\n        obj.setLogger(l);\n    }\n")))
        self.assertEqual(1, len(check_text("Logger.qm",
            "    static setLoggerOf(*object obj) {\n        if (x) {\n        }\n    }\n"
            "    static other(*object obj) {\n        obj.setLogger(l);\n    }\n")))
        self.assertEqual([], check_text("Logger.qm",
            "    static setLoggerOf(*object obj) {\n        if (x) {\n            obj.setLogger(l);\n        }\n"
            "    }\n"))
        self.assertEqual(1, len(check_text("Logger.qm",
            "    static restoreLogger(*object obj) {\n        obj.setLogger(l);\n    }\n")))
        self.assertEqual(1, len(check_text("Logger.qm", "        obj.setLogger(logger);\n")))
        self.assertEqual(1, len(check_text("Logger.qm",
            "        obj.setLogger(LoggerWrapper::getLoggerForObject(logger, obj));\n")))
        # a call without arguments gives no logger
        self.assertEqual([], check_text("X.qc", "    return client.startPollConnect();\n"))
        self.assertEqual([], check_text("X.qc",
            "    return conn.startPollConnect(Logger::LoggerWrapper::getLoggerForObject(getLogger(), conn));\n"))

    def test_allowed_overrides_exist(self):
        # every entry of ALLOWED_OVERRIDES is still a class of its file with a setLogger() method
        for (rel, cls) in ALLOWED_OVERRIDES:
            code = strip_code((QLIB / rel).read_text(errors="replace"))
            found = [body for name, bases, start, end in class_bodies(code) if name == cls
                for body in (code[start:end],) if SET_LOGGER_DEF_RE.search(body)]
            self.assertEqual(1, len(found), (rel, cls))

    def test_overrides_detect(self):
        base = "class LoggerWrapper inherits LoggerInterface {\n    setLogger(*LoggerInterface l) {\n    }\n}\n"
        bad = (
            # no call of the base class's method
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        Logger::LoggerWrapper::setLoggerOf(rest, logger);\n    }\n}\n",
            # through another class, with namespaces and an access modifier
            "class Q inherits private Ns::P {\n    setLogger(*LoggerInterface logger) {\n    }\n}\n"
            "class P inherits DataProvider::LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        LoggerWrapper::setLogger(logger);\n    }\n}\n",
            # the logger is given on before the owner check
            "class P inherits Logger::LoggerWrapper {\n    public setLogger(*LoggerInterface logger) {\n"
            "        LoggerWrapper::setLoggerOf(rest, logger);\n        LoggerWrapper::setLogger(logger);\n    }\n}\n",
            # a call on self is not the base class's method
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        self.setLogger(logger);\n    }\n}\n",
            # the base call only in a branch
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        if (x) {\n            LoggerWrapper::setLogger(logger);\n        }\n"
            "        LoggerWrapper::setLoggerOf(rest, logger, self);\n    }\n}\n",
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        try {\n            LoggerWrapper::setLogger(logger);\n        } catch (hash<ExceptionInfo> ex) {\n"
            "        }\n    }\n}\n",
            # the decision to give the logger before the owner check
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        bool b = LoggerWrapper::mayGiveLoggerTo(rest, logger, self);\n"
            "        LoggerWrapper::setLogger(logger);\n    }\n}\n",
            # setLoggerAndGiveTo() only in a branch
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        if (x) {\n            LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));\n        }\n    }\n}\n",
        )
        for src in bad:
            self.assertEqual(1, len(check_overrides((("X.qc", strip_code(base)), ("Y.qc", strip_code(src))))), src)

    def test_overrides_accept(self):
        base = "class LoggerWrapper inherits LoggerInterface {\n    setLogger(*LoggerInterface l) {\n    }\n}\n"
        good = (
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        Logger::LoggerWrapper::setLogger(logger);\n        LoggerWrapper::setLoggerOf(rest, logger);\n"
            "    }\n}\n",
            "class P inherits Base {\n    setLogger(*LoggerInterface logger) {\n"
            "        Base::setLogger(logger);\n    }\n}\nclass Base inherits LoggerWrapper {\n}\n",
            # the helper that makes the owner check and stores the logger
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, track_rest));\n    }\n}\n",
            # a lock before the base call, and the base call before the decision
            "class P inherits LoggerWrapper {\n    setLogger(*LoggerInterface logger) {\n"
            "        AutoLock al(m);\n        LoggerWrapper::setLogger(logger);\n"
            "        if (v && LoggerWrapper::mayGiveLoggerTo(v, logger, self)) {\n"
            "            LoggerWrapper::setLoggerOf(v, logger, self);\n        }\n    }\n}\n",
            # not a class that inherits LoggerWrapper
            "class P inherits Other {\n    setLogger(*LoggerInterface logger) {\n"
            "        LoggerWrapper::setLoggerOf(rest, logger);\n    }\n}\n",
            # a call of setLogger() in another method is not a definition
            "class P inherits LoggerWrapper {\n    f() {\n        setLogger(l);\n    }\n}\n",
            # the method of a nested block is not the class's own
            "class P inherits LoggerWrapper {\n    f() {\n        code c = sub () {\n"
            "            setLogger(*LoggerInterface logger) {\n        };\n    }\n}\n",
        )
        for src in good:
            self.assertEqual([], check_overrides((("X.qc", strip_code(base)), ("Y.qc", strip_code(src)))), src)

    def test_client_members(self):
        held = "    private {\n        *RestClientIo::RestClientIo rest;\n    }\n"
        second = "    private:internal {\n        transient AbcRestClientIo iam;\n    }\n"
        method = "    setLogger(*LoggerInterface logger) {\n        LoggerWrapper::%s;\n    }\n"
        plain = method % "setLogger(logger)"
        one = method % "setLoggerAndGiveTo(logger, (rest,))"
        both = method % "setLoggerAndGiveTo(logger, (rest, iam))"
        # a hash or list of clients, as SendCloudDataProviderBase holds
        many = "    private {\n        %s clients;\n    }\n"
        all_of = method % "setLoggerAndGiveTo(logger, (rest,) + clients)"
        local = "    f() {\n        RestClientIo::RestClientIo c;\n    }\n"
        for cls, body, count in (
            ("P", held + plain, 1),
            ("P", held + second + one, 1),
            ("P", held + second + plain, 2),
            ("P", held + one, 0),
            ("P", held + second + both, 0),
            ("P", held + many % "hash<string, RestClientIo::RestClientIo>" + one, 1),
            ("P", held + many % "*hash<string, *AbcRestClientIo>" + one, 1),
            ("P", held + many % "list<RestClientIo::RestClientIo>" + one, 1),
            ("P", held + many % "transient *list<*RestClientIo>" + one, 1),
            ("P", held + many % "softlist<RestClientIo>" + one, 1),
            ("P", held + many % "hash<string, RestClientIo>" + all_of, 0),
            # a member with an initial value
            ("P", "    private {\n        *RestClientIo rest = NOTHING;\n    }\n" + plain, 1),
            # not a hash of clients
            ("P", held + many % "hash<string, string>" + one, 0),
            # a local variable is not a member, a class without a method of its own and a client are not checked
            ("P", local + plain, 0),
            ("P", held, 0),
            ("AbcRestClientIo", held + plain, 0),
        ):
            src = "class %s inherits LoggerWrapper {\n%s}\n" % (cls, body)
            self.assertEqual(count, len(check_client_members("Y.qc", strip_code(src))), src)

    def test_allowed_client_members_exist(self):
        # every entry of ALLOWED_CLIENT_MEMBERS is still needed
        for key in ALLOWED_CLIENT_MEMBERS:
            code = strip_code((QLIB / key[0]).read_text(errors="replace"))
            with unittest.mock.patch.dict(ALLOWED_CLIENT_MEMBERS, clear=True):
                self.assertEqual(1, sum("member %s " % key[2] in e for e in check_client_members(key[0], code)), key)

    def test_strip_code(self):
        # lines are kept, and code after a string, a comment or a regular expression is kept
        src = "a = 'x\"y'; b();\n# c.setLogger(x)\nif (s =~ /\"#/i) { d(); }\ne =~ tr/a/b/; f();\n"
        code = strip_code(src)
        self.assertEqual(src.count("\n"), code.count("\n"))
        for name in ("b()", "d()", "f()"):
            self.assertIn(name, code)
        self.assertNotIn("setLogger", code)
        # the text "/*" in a string or a regular expression starts no comment
        for text in ('"image/*"', "'image/*'", '"a \\" /* b"', "x =~ /a\\/*b/"):
            self.assertIn("c.setLogger(x)", strip_code("a = %s;\nc.setLogger(x);\nb = \"*/\";\n" % text), text)


if __name__ == "__main__":
    unittest.main()
