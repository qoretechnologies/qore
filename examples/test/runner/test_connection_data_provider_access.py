#!/usr/bin/env python3
"""Every data provider of a connection class in qlib is made after the access check of the connection.

AbstractConnection::requireSandboxAccess() decides whether a sandboxed caller may use a connection; the other methods
that make this check are listed here, and none calls checkSandboxAccess(), which a subclass can replace.  get(),
getAsync() and getLentDataProviderSource() make the check as their first statement, but getDataProvider() is overridden
in each connection class, so the base class cannot make it for them.  This check reads every getDataProvider() of a connection
class: before it creates an object, calls a method that is not known to be harmless, loads a module for a provider that
it gives its members, or returns, it must have called one of the three methods in the same block or in one around it.
It may also give the connection itself to a data provider whose constructor takes its client with get() or getAsync(),
leave the call to the getDataProvider() of its base class, or throw.

Not detected: a check that does not always run within its statement (with ?:, && or ||, in a closure, or in another case
of a switch), and in a data provider that is given the connection: a second constructor for a connection that does not
take the client with the check, a call that is made on one path only, a method that makes a client before it, and a
client that is made in the arguments for the constructor of its base class.

getDataProviderImpl() runs only for
AbstractConnection::getDataProvider(), which has the object that it calls it on from getLentDataProviderSource().

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

BASE = "AbstractConnection"
# the methods of the base class that make the check first
CHECKED = ("get", "getAsync", "getLentDataProviderSource")
# data providers that are given the connection itself, but are not in qlib: the class, and where it is to be found
NOT_IN_QLIB = {
    "NetSuiteDataProvider": "NetSuiteRestClient.qm: the module does not exist yet, so load_module() throws",
}

# the methods whose first statement is the check
CHECK_FIRST = {(cls, method) for cls, methods in {
    BASE: ("get", "getAsync", "getFileLocationHandler", "getFileLocationRedirect", "getLentDataProviderSource",
        "getPollImpl", "ping"),
    "AbstractRestConnection": ("getPollImpl", "startPollConnect"),
    "GoogleCloudStorageRestConnection": ("getAccessToken",),
    "HttpBasedConnection": ("startPollConnect", "startPollRequest"),
    "HttpConnection": ("startPollConnect", "startPollRequest"),
    "ImapConnection": ("startPollConnect",),
    "Pop3Connection": ("startPollConnect", "startPollFetch"),
    "ServerSentEventConnection": ("startPollConnect",),
    "SmtpConnection": ("startPollConnect", "startPollSend"),
    "UnstructuredRestConnection": ("getPlatformClient",),
    "VoyageRestConnection": ("startPollConnect",),
    "WebSocketConnectionObject": ("startPollConnect",),
}.items() for method in methods}
# a call of the check that a subclass can replace, not that of the catalog
REPLACEABLE_RE = re.compile(r"(?<!DataProviderActionCatalog::)(?<!\.)\bcheckSandboxAccess\s*\(")

CLASS_RE = re.compile(r"(?:^|\s)class\s+([A-Za-z_][\w:]*)(?:\s+inherits\s+([^{]*))?$", re.S)
METHOD_RE = re.compile(r"([A-Za-z_]\w*)\s*\([^{]*$", re.S)
# a definition in the source as it is written, to check that the scanner has seen every one
DEFINITION_RE = re.compile(r"^[ \t]*(?:[a-z:]+ )*(?:DataProvider::)?AbstractDataProvider getDataProvider\(.*\{$", re.M)
BLOCK_RE = re.compile(r"^(?:if|else|while|for|foreach|switch|try|catch|do|on_exit|on_error|on_success|context)\b|^$")
OWN = r"(?<![\w.:])(?:self\.|([A-Za-z_]\w*)::)?"
CHECK_RE = re.compile(OWN + r"(?:" + "|".join(CHECKED) + r")\s*\(")
SOURCE_RE = re.compile(OWN + r"getLentDataProviderSource\s*\(")
CALL_RE = re.compile(r"(?<![\w$])((?:[\w:]+[.:]+)*[A-Za-z_]\w*)\s*\(")
# what a method may call before the check: these make no client and connect to nothing
HARMLESS = {"load_module", "checkCallerClientDomains", "hasDataProvider", "getType", "sprintf", "if", "foreach",
    "in", "while", "switch", "return", "throw", "cast"}
DELEGATE_RE = re.compile(r"^return\s+(?:self\.|([A-Za-z_]\w*)::)?getDataProvider\s*\(")
# statements without a block that do not always run, or run at the end
NOT_ALWAYS_RE = re.compile(r"^(?:if|else|while|for|foreach|on_exit|on_error|on_success)\b")
CREATE_RE = re.compile(r"\bnew\s+[A-Za-z_]|\bcreate_object\s*\(|\bnewObject\w*\s*\(|\bget(?:Async)?Impl\s*\("
    r"|^[A-Z][\w:]*(?:<[^>;]*>)?\s+[a-z_]\w*\s*\(")
LOAD_RE = re.compile(r"\bload_module\s*\(|\bClass::forName\s*\(")
SELF_RE = re.compile(r"^return\s+create_object\s*\(\s*\"([\w:]+)\"\s*,\s*self\s*\)\s*$")


def blank(src):
    """Returns the source with comments, strings and regular expressions replaced by spaces, at the same offsets"""
    out = list(src)
    i = 0
    n = len(src)

    def clear(a, b):
        for k in range(a, min(b, n)):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        c = src[i]
        if src.startswith("/*", i):
            end = src.find("*/", i + 2)
            end = n if end < 0 else end + 2
            clear(i, end)
        elif c == "#" and src[i - 1:i] != "$":
            end = src.find("\n", i)
            end = n if end < 0 else end
            clear(i, end)
        elif c in "\"'`":
            end = i + 1
            while end < n and src[end] != c:
                # single quotes and backticks use their contents verbatim
                end += 2 if c == '"' and src[end] == "\\" else 1
            clear(i + 1, end)
            end += 1
        elif src.startswith(("=~", "!~"), i):
            m = re.compile(r"[=!]~\s*(?:(m|x|s|tr)?/)").match(src, i)
            if not m:
                i += 2
                continue
            end = m.end()
            for _ in range(2 if m.group(1) in ("s", "tr") else 1):
                while end < n and src[end] != "/":
                    end += 2 if src[end] == "\\" else 1
                end += 1
            clear(m.end(), end - 1)
        else:
            i += 1
            continue
        i = end
    return "".join(out)


class Source:
    """The classes and the methods of a file"""

    def __init__(self, path):
        self.path = path
        # the module: the directory of a separated module, or the file
        self.module = path.parent.name if path.with_name(path.parent.name + ".qm").is_file() else path.stem
        self.raw = path.read_text(errors="replace")
        self.code = blank(self.raw)
        # {class: [parent, ...]}
        self.classes = {}
        # [(class, method, start of the body, end of the body), ...]
        self.methods = []
        self.read()

    def read(self):
        stack = []
        start = 0
        parens = 0
        for m in re.finditer(r"[;{}()]", self.code):
            i = m.start()
            c = m.group(0)
            if c in "()":
                parens += 1 if c == "(" else -1
                continue
            if c == "{":
                header = self.code[start:i].strip()
                mc = CLASS_RE.search(header) if parens == 0 else None
                mm = METHOD_RE.search(header) if stack and stack[-1][0] == "class" and parens == 0 else None
                if mc:
                    cls = mc.group(1).split("::")[-1]
                    self.classes[cls] = [p.split()[-1] for p in (mc.group(2) or "").split(",") if p.strip()]
                    stack.append(("class", cls, i))
                elif mm:
                    stack.append(("method", stack[-1][1], i, mm.group(1)))
                else:
                    stack.append(("block", None, i))
            elif c == "}" and stack:
                top = stack.pop()
                if top[0] == "method":
                    self.methods.append((top[1], top[3], top[2] + 1, i))
            if parens == 0 or c == "}" or c == "{":
                start = i + 1

    def line(self, offset):
        return self.raw.count("\n", 0, offset) + 1


def statements(code, start, end):
    """Yields ("open"|"close"|"stmt", start, end) for the statements and the blocks of a method body"""
    depth = 0
    begin = start
    braces = []
    for m in re.finditer(r"[;{}()\[\]]", code[start:end]):
        i = start + m.start()
        c = m.group(0)
        if c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        elif c == "{":
            if depth == 0 and BLOCK_RE.search(code[begin:i].strip()):
                yield "open", begin, i
                braces.append(True)
                begin = i + 1
            else:
                # a hash, a slice or a closure in an expression
                braces.append(False)
                depth += 1
        elif c == "}":
            if braces and not braces.pop():
                depth -= 1
            else:
                yield "close", i, i
                begin = i + 1
        elif depth == 0:
            yield "stmt", begin, i
            begin = i + 1


def first_unknown_call(text, before=None):
    """Returns the first call that is not known to be harmless, if its arguments end before the given position"""
    for m in CALL_RE.finditer(text, 0, len(text) if before is None else before):
        if m.group(1) in HARMLESS:
            continue
        depth = 0
        for i in range(m.end() - 1, len(text) if before is None else before):
            depth += {"(": 1, ")": -1}.get(text[i], 0)
            if not depth:
                return m.group(1)
    return None


class Library:
    def __init__(self, files):
        self.sources = [Source(p) for p in files]
        # {class: [source, ...]}; modules can have classes with the same name
        self.owner = {}
        for s in self.sources:
            for name in s.classes:
                self.owner.setdefault(name, []).append(s)

    def resolve(self, ref, s):
        """Returns the classes that a name in a source can mean, as [(class, source), ...]"""
        scope, _, name = ref.rpartition("::")
        owners = self.owner.get(name, [])
        for module in (scope.split("::")[0], s.module):
            found = [o for o in owners if o.module == module]
            if found:
                return [(name, o) for o in found]
        return [(name, o) for o in owners]

    def derives(self, name, s, seen=()):
        """Returns True if a class of a source is a connection class"""
        if name == BASE:
            return True
        if (name, s) in seen:
            return False
        parents = s.classes.get(name, ())
        return any(p.split("::")[-1] == BASE for p in parents) or any(self.derives(n, o, seen + ((name, s),))
            for p in parents for n, o in self.resolve(p, s))

    def connections(self):
        return {(name, s) for name, sources in self.owner.items() for s in sources if self.derives(name, s)}

    def methods(self, name):
        """Yields the methods with the name, or all methods, of the connection classes"""
        for s in self.sources:
            for cls, method, start, end in s.methods:
                if (name is None or method == name) and self.derives(cls, s):
                    yield s, cls, method, start, end

    def provider_error(self, name):
        """Returns why a data provider that is given the connection is not known to take its client with the check"""
        name = name.split("::")[-1]
        if name in NOT_IN_QLIB:
            return None
        if name not in self.owner:
            return f"{name} is not in qlib"
        classes = [(name, o) for o in self.owner[name]]
        seen = []
        while classes:
            taken = False
            parents = []
            for cls, s in classes:
                seen.append((cls, s))
                for c, method, start, end in s.methods:
                    if c != cls or method != "constructor":
                        continue
                    body = s.code[start:end]
                    if re.search(r"\.get(?:Async)?Impl\s*\(", body):
                        return f"{cls}::constructor() calls getImpl() or getAsyncImpl() of the connection"
                    m = re.search(r"\bconn\.get(?:Async)?\s*\(", body)
                    if m and re.search(r"(?m)" + CREATE_RE.pattern.replace("|^", r"|^\s*"), body[:m.start()]):
                        return f"{cls}::constructor() creates an object before it takes the client"
                    taken = taken or bool(m)
                parents += [r for p in s.classes[cls] for r in self.resolve(p, s)]
            if taken:
                return None
            classes = [c for c in parents if c not in seen]
        return f"no constructor of {name} takes the client with conn.get() or conn.getAsync()"

    def own_scope(self, scope, s):
        """Returns True if a call has no scope or that of a connection class, so it is made on the connection"""
        return not scope or scope == BASE or any(self.derives(*c) for c in self.resolve(scope, s))

    def makes_check(self, text, s):
        """Returns True if the text calls one of the methods that make the check on the connection first"""
        for m in CHECK_RE.finditer(text):
            if self.own_scope(m.group(1), s):
                return not first_unknown_call(text, m.start())
        return False

    def delegates(self, text, s):
        """Returns True if the text returns what another getDataProvider() of the connection makes, and nothing else"""
        m = DELEGATE_RE.search(text)
        return bool(m) and self.own_scope(m.group(1), s) and not first_unknown_call(text[m.end():])

    def error(self, s, start, end):
        """Returns the line and the reason why a getDataProvider() is reported, or None"""
        code = s.code
        source = bool(SOURCE_RE.search(code, start, end))
        checked = [False]
        ended = False
        for kind, a, b in statements(code, start, end):
            if kind == "close":
                checked.pop()
                continue
            text = code[a:b].strip()
            made = self.makes_check(text, s) and (kind == "open" or not NOT_ALWAYS_RE.search(text))
            delegated = self.delegates(text, s)
            ok = any(checked) or made
            at = s.line(a + len(code[a:b]) - len(code[a:b].lstrip()))
            if source and LOAD_RE.search(text) and not ok:
                return at, "loads a module before getLentDataProviderSource()"
            if not ok and (CREATE_RE.search(text) or text.startswith("return")) and not delegated:
                m = SELF_RE.search(s.raw[a:b].strip())
                why = self.provider_error(m.group(1)) if m else "no access check on this path"
                if why:
                    return at, why
            elif not ok and not delegated:
                call = first_unknown_call(text)
                if call:
                    return at, f"calls {call}() before the access check"
            if kind == "open":
                # a check in the condition has been made after it, too
                checked[-1] = checked[-1] or made and text.startswith(("if", "switch"))
                checked.append(ok)
                ended = False
            else:
                checked[-1] = ok
                ended = len(checked) == 1 and text.startswith(("return", "throw", "rethrow"))
        return None if ended else (s.line(end), "the last statement is not a return or a throw")

    def errors(self):
        rv = []
        for s, cls, method, start, end in self.methods("getDataProvider"):
            err = self.error(s, start, end)
            if err:
                rv.append(f"{s.path.name}:{err[0]}: {cls}::getDataProvider(): {err[1]}")
        return rv


def first_statement(s, start, end):
    """Returns the first statement, with its block, without white space"""
    code = s.code[start:end]
    stop = code.find("}") + 1 if re.match(r"\s*if\b", code) else code.find(";") + 1
    return re.sub(r"\s+", "", code[:stop])


class ConnectionDataProviderAccessTest(unittest.TestCase):
    maxDiff = None

    @classmethod
    def setUpClass(cls):
        cls.lib = Library(sorted(QLIB.rglob("*.q[mc]")))

    def test_scanner_sees_every_definition(self):
        seen = 0
        for s in self.lib.sources:
            written = len(DEFINITION_RE.findall(s.raw))
            scanned = sum(1 for m in s.methods if m[1] == "getDataProvider")
            self.assertEqual(written, scanned, str(s.path.relative_to(ROOT)))
            seen += scanned
        self.assertGreater(seen, 100)
        for name in ("HttpConnection", "WebSocketConnectionObject", "ServerSentEventConnection", "ConnectConnection",
                     "GoogleCloudStorageRestConnection", "FilesystemConnection", "SalesforceRestConnection"):
            self.assertTrue(any(c[0] == name for c in self.lib.connections()), name)
        # a class of a server, with the name of a connection class of another module
        self.assertEqual(["ServerSentEventClient"], sorted(s.module for c, s in self.lib.connections()
            if c == "ServerSentEventConnection"))

    def test_every_data_provider_is_checked(self):
        self.assertEqual([], self.lib.errors(), "call getLentDataProviderSource(), get() or getAsync() first")

    def test_base_methods_check_first(self):
        expect = "if(SandboxManager::isRestricted()){requireSandboxAccess(True);}"
        found = {}
        for s, cls, method, start, end in self.lib.methods(None):
            if cls == BASE and method in CHECKED:
                found[method] = first_statement(s, start, end)
        self.assertEqual({m: expect for m in CHECKED}, found)

    def test_public_methods_check_first(self):
        expect = "if(SandboxManager::isRestricted()){requireSandboxAccess(True);}"
        found = {(cls, method) for s, cls, method, start, end in self.lib.methods(None)
            if first_statement(s, start, end) == expect}
        self.assertEqual(CHECK_FIRST, found)

    def test_replaceable_check_is_not_called(self):
        found = []
        for s, cls, method, start, end in self.lib.methods(None):
            # the base class calls it here, and an override can call the one of its base class
            if (cls, method) == (BASE, "requireSandboxAccess") or method == "checkSandboxAccess":
                continue
            found += [f"{s.path.name}:{s.line(start + m.start())}: {cls}::{method}()"
                for m in REPLACEABLE_RE.finditer(s.code[start:end])]
        # a call on a connection that is made elsewhere
        for s in self.lib.sources:
            found += [f"{s.path.name}:{s.line(m.start())}"
                for m in re.finditer(r"\.checkSandboxAccess\s*\(", s.code)]
        self.assertEqual([], found, "call requireSandboxAccess()")

    def test_base_check_comes_before_the_replaceable_one(self):
        body = [re.sub(r"\s+", "", s.code[start:end]) for s, cls, method, start, end in self.lib.methods(None)
            if (cls, method) == (BASE, "requireSandboxAccess")]
        self.assertEqual(["if(sandboxed??SandboxManager::isRestricted()){checkModuleAccess();"
            "if(*stringapp=sandbox_access_app){DataProviderActionCatalog::checkDeferredSandboxAccess(app);}}"
            "checkSandboxAccess(sandboxed);"], body)

    def test_overrides_reach_the_base_method(self):
        found = []
        for name in ("get", "getAsync"):
            for s, cls, method, start, end in self.lib.methods(name):
                if cls == BASE:
                    continue
                if not re.search(r"\b[A-Za-z_]\w*::" + name + r"\s*\(", s.code[start:end]):
                    found.append(f"{s.path.name}:{s.line(start)}: {cls}::{method}()")
        self.assertEqual([], found, "a version of get() or getAsync() must call the one of the base class")

    def test_subtypes_come_through_the_base_method(self):
        found = {(cls, method) for s, cls, method, start, end in self.lib.methods(None)
            if re.search(r"\bgetDataProviderImpl\s*\(", s.code[start:end])}
        self.assertEqual({(BASE, "getDataProvider")}, found)

    def test_missing_providers_are_missing(self):
        self.assertEqual([], [name for name in NOT_IN_QLIB if name in self.lib.owner], "remove the entry")

    def check(self, body, provider="self.client = conn.getAsync();"):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "X.qc"
            p.write_text("""
public class XProviderBase inherits AbstractDataProvider {
    constructor(object conn) {
        %s
    }
}

public class XProvider inherits XProviderBase {
    constructor(object conn) : XProviderBase(conn) {
    }
}

public class XBase inherits ConnectionProvider::AbstractConnection {
}

public class XConnection inherits XBase {
    #! getDataProvider() { "
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        %s
    }
}
""" % (provider, body))
            lib = Library([p])
            self.assertEqual(1, len(list(lib.methods("getDataProvider"))))
            return [e.split("(): ", 1)[1] for e in lib.errors()]

    def test_detects_a_class_without_the_check(self):
        none = ["no access check on this path"]
        # a client of its own, and the options of the connection
        self.assertEqual(none, self.check('return new XProvider({"client": getImpl(False)});'))
        self.assertEqual(none, self.check('return new XProvider(opts{"a", "b"});'))
        self.assertEqual(none, self.check('object o = src.getAsyncImpl(False); return new XProvider(o);'))
        # the same through a variable, a factory or a method that is not known
        self.assertEqual(none, self.check('hash<auto> h = {"url": url}; return create_object("XProvider", h);'))
        self.assertEqual(none, self.check('return makeProvider(self);'))
        # a check only on one path, after the client, in a string, in a comment, or of another object
        self.assertEqual(none, self.check('if (a) { getAsync(); } return new XProvider(opts);'))
        self.assertEqual(none, self.check('object o = getImpl(); get(); return new XProvider(o);'))
        self.assertEqual(none, self.check('return new XProvider("getAsync()");'))
        self.assertEqual(none, self.check('/* get() */ return new XProvider(opts); # get()\n'))
        self.assertEqual(none, self.check('return new XProvider(cache.get());'))
        self.assertEqual(none, self.check('while (a) { getAsync(); } return new XProvider(opts);'))
        # a method of another class with the same name
        self.assertEqual(none, self.check('return new XProvider(opts, SomeType::get("a"));'))
        # a client before the check in the same statement, and one that is given to the base class
        self.assertEqual(none, self.check('return new XProvider(getImpl(False), get());'))
        self.assertEqual(none, self.check('return XBase::getDataProvider({"client": getImpl(False)});'))
        self.assertEqual(none, self.check('return XBase::getDataProvider({"client": makeClient()});'))
        self.assertEqual(none, self.check('return Other::getDataProvider(opts);'))
        self.assertEqual(none, self.check('return new XProvider(makeClient(), get());'))
        self.assertEqual(none, self.check('return new XProvider(new HTTPClient(opts), get());'))
        self.assertEqual(none, self.check('return a ? new Y(opts) : create_object("XProvider", self);'))
        # a check that does not always run, or runs at the end
        for word in ("if (a)", "foreach auto i in (l)", "on_exit"):
            self.assertEqual(["calls get() before the access check"],
                self.check(word + ' get(); return new XProvider(opts);'), word)
        # a method of its own, before the check
        self.assertEqual(["calls makeClient() before the access check"],
            self.check('object o = makeClient(); get(); return new XProvider(o);'))
        self.assertEqual(["calls src.connect() before the access check"],
            self.check('src.connect(); return new XProvider(getAsync());'))
        # a module that is loaded before the check
        self.assertEqual(["loads a module before getLentDataProviderSource()"],
            self.check('load_module("X"); object o = getLentDataProviderSource(); return new XProvider(o);'))
        # a provider that is given the connection and takes the client without the check, or is not known
        self.assertEqual(["XProviderBase::constructor() calls getImpl() or getAsyncImpl() of the connection"],
            self.check('return create_object("XProvider", self);', "self.client = conn.getImpl();"))
        self.assertEqual(["XProviderBase::constructor() creates an object before it takes the client"],
            self.check('return create_object("XProvider", self);',
                "self.other = new HTTPClient(conn.opts); self.client = conn.getAsync();"))
        self.assertEqual(["no constructor of XProvider takes the client with conn.get() or conn.getAsync()"],
            self.check('return create_object("XProvider", self);', "self.url = conn.url;"))
        self.assertEqual(["YProvider is not in qlib"], self.check('return create_object("YProvider", self);'))
        self.assertEqual(["the last statement is not a return or a throw"], self.check('getAsync();'))

    def test_accepts_a_class_with_the_check(self):
        for body in (
            'load_module("X"); return create_object("XProvider", getAsync());',
            'load_module("X"); return create_object("XProvider", self);',
            'return new XProvider({"client": get()} + constructor_options);',
            'hash<auto> h = {"client": self.getAsync()}; return new XProvider(h);',
            'object src = getLentDataProviderSource(); if (a) { load_module("X"); } return new XProvider(src.opts);',
            'if (!hasDataProvider()) { return AbstractConnection::getDataProvider(); } getAsync(); '
                'return new XProvider(a);',
            'if (a) { object o = getAsync(False); return o.getValidator().getDataProvider(o); } '
                'return new XProvider(get());',
            'throw "ERROR", sprintf("%s", getType());',
            'return new XProvider(XBase::getAsync());',
            'checkCallerClientDomains(DOM_NETWORK); return new XProvider(get());',
        ):
            self.assertEqual([], self.check(body), body)


if __name__ == "__main__":
    unittest.main()
