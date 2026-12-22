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
  class or of a static method, ``Class::setLogger(...)``, nor ``self.setLogger(...)``), unless ALLOWED lists it with
  its reason;
- for each call with arguments of another method that is given a logger for the object (LOGGER_METHODS:
  ``postponeUpdateOptions()`` and ``startPollConnect()``) whose receiver is not a name or whose argument is not
  ``getLoggerForObject(<logger>, <receiver>)``; the name must be a local variable or a parameter, not a member, which
  the check cannot tell and the review of the change checks; a call without arguments gives no logger and is accepted;
- for each dynamic call of these methods with call_object_method() or call_object_method_args() and the name of the
  method as a string literal.

A call through the reflection API (``Method::call()`` and the like) is not seen; the library makes none.

A logger that is given to another object in another way (an option of a constructor, a member assigned directly) is
not seen; such code also gives the logger with getLoggerForObject().

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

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

#: calls of setLogger() on another object that the check accepts: (file relative to qlib, the call without white
#: space) -> reason
ALLOWED = {
    ("Logger.qm", "obj.setLogger(LoggerWrapper::getLoggerForObject(logger,obj))"):
        "LoggerWrapper::setLoggerOf() itself",
    ("OpenApi3.qm", "deps.setLogger(owner_key,logger)"):
        "OpenApi3RuntimeDeps is final (no tenant subclass can stand in for it), setLogger() requires the module's "
        "owner key, and it only stores the value for #8992 published-object checks",
}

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


def call_text(code, m):
    """Returns the text of the call that starts at the match without white space, or None if it is not terminated"""
    end = closing(code, m.end())
    return None if end < 0 else re.sub(r"\s+", "", code[m.start("receiver"):end + 1])


def check_text(rel, text):
    """Returns the errors of the source of a file"""
    code = strip_code(text)
    errors = []
    for m, receiver in other_object_calls(code, SET_LOGGER_RE):
        if (rel, call_text(code, m)) in ALLOWED:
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


def check_all():
    """Returns the errors of all qlib sources, and the number of calls of setLoggerOf() found"""
    errors = []
    count = 0
    for path in sorted(QLIB.rglob("*.q[mc]")):
        rel = str(path.relative_to(QLIB))
        text = path.read_text(errors="replace")
        errors += check_text(rel, text)
        count += len(SET_OBJECT_LOGGER_RE.findall(strip_code(text)))
    return errors, count


class LoggerForwardersTest(unittest.TestCase):
    def test_qlib(self):
        errors, count = check_all()
        self.assertEqual([], errors, "\n" + "\n".join(errors))
        # the check must see the forwarders of qlib (96 when it was written)
        self.assertGreater(count, 90)

    def test_allowed_exist(self):
        # every entry of ALLOWED is still a call in its file
        for (rel, call) in ALLOWED:
            code = strip_code((QLIB / rel).read_text(errors="replace"))
            calls = [call_text(code, m) for m, r in other_object_calls(code, SET_LOGGER_RE)]
            self.assertEqual(1, calls.count(call), (rel, call))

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
        # setLoggerOf() itself, and no other call in its file
        self.assertEqual([], check_text("Logger.qm",
            "        obj.setLogger(LoggerWrapper::getLoggerForObject(logger, obj));\n"))
        self.assertEqual(1, len(check_text("Logger.qm", "        obj.setLogger(logger);\n")))
        # a call without arguments gives no logger
        self.assertEqual([], check_text("X.qc", "    return client.startPollConnect();\n"))
        self.assertEqual([], check_text("X.qc",
            "    return conn.startPollConnect(Logger::LoggerWrapper::getLoggerForObject(getLogger(), conn));\n"))

    def test_strip_code(self):
        # lines are kept, and code after a string, a comment or a regular expression is kept
        src = "a = 'x\"y'; b();\n# c.setLogger(x)\nif (s =~ /\"#/i) { d(); }\ne =~ tr/a/b/; f();\n"
        code = strip_code(src)
        self.assertEqual(src.count("\n"), code.count("\n"))
        for name in ("b()", "d()", "f()"):
            self.assertIn(name, code)
        self.assertNotIn("setLogger", code)


if __name__ == "__main__":
    unittest.main()
