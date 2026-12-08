#!/usr/bin/env python3
"""Every client that qlib creates from another client gets the URL path mask of that client (qore#8810).

A REST client can have a URL path mask (RestClientIo::setUrlPathMask(), RestClient::setUrlPathMask()), which masks the
secret segments of its URL paths in its exceptions and logs.  A client created from another client (from its options,
getConstructorOptions(), from its URL, getUrl(), or with its connection manager, getConnectionManager()) masks as that
client does only if it is created with the url_path_mask_source constructor option of RestClientIo, or is given the
mask with RestClientIo::inheritUrlPathMaskFrom().  The mask itself is given to no code outside of the client classes.

The check finds the methods of the classes in qlib (.qm and .qc files) that call getConstructorOptions() or
getConnectionManager() or getUrl() on another object and create objects from them (new, create_object(), a declaration
with arguments or a create...Client() factory), directly or through a variable, and fails for each method with a
creation that neither uses url_path_mask_source nor creates an object that inheritUrlPathMaskFrom() is called on nor
creates only objects of classes whose constructors set the option (with the source argument given, for a class that
sets it only when a source is given), and that ALLOWED does not list with its reason.  It also fails if a client class
has a method that gives the mask out, and if the constructor body of a subclass of RestClientIo makes a call that may
send a request other than constructorLogin(), which masks the exceptions of the login with the mask of the client.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_lent_connection_source as lent  # noqa: E402
from test_lent_connection_source import CREATE_RE, strip_code  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a call that derives a client from another object's options or manager
DERIVE_RE = re.compile(r"[\w)\]]\s*\.\s*(getConstructorOptions|getConnectionManager)\s*\(")
# a call of getUrl() on another object
URL_RE = re.compile(r"[\w)\]]\s*\.\s*getUrl\s*\(")
# the mechanism; the option is a string, which strip_code() empties, so it is replaced by a token first
OPTION_TOKEN = "URL_PATH_MASK_SOURCE_OPTION"
MECHANISM_RE = re.compile(r"\b" + OPTION_TOKEN + r"\b|\binheritUrlPathMaskFrom\s*\(")
# a copy of a client, which has its mask (RestClientIo::copyWithUrl(), RestClient::copyWithUrl())
COPY_RE = re.compile(r"\bcopyWithUrl\s*\(")
# a call of a factory that creates a client (RestIoSupport::createClient())
FACTORY_RE = re.compile(r"\bcreate\w*Client\s*\(")
# the class that an object creation statement creates
CREATED_RE = re.compile(r"\bnew\s+([A-Za-z_][\w:]*)|^\s*([A-Z][\w:]*)(?:<[^>;]*>)?\s+[a-z_]\w*\s*\(", re.M)

# methods that call getConstructorOptions(), getConnectionManager() or getUrl() on another object and create objects
# that are not clients derived from it: (file relative to qlib, class, method) -> reason
ALLOWED = {
    ("AssemblyAiRestClient.qm", "AssemblyAiRestClientIo", "openWebSocket"):
        "a WebSocketClient on the URL of a service client, which sends the connection key in a header; it is not a "
        "REST client and has no URL path mask",
    ("BedrockRestClient.qm", "BedrockRestConnection", "pingImpl"):
        "the control-plane client of the connection's ping, created from the connection, not from a masked client",
    ("ServerSentEventClient/ServerSentEventClientDataProviderBase.qc", "ServerSentEventClientDataProviderBase",
     "getAsyncClient"):
        "an SSE client, which has no URL path mask",
    # the request operations of a client use its own manager and create connectors of the client, whose errors leave
    # through the request paths of the client, which mask them
    ("RestClientIo.qm", "RestClientIoAsyncRequestOperation", "continuePollIntern"):
        "a connector of the client itself, on its manager",
    ("RestClientIo.qm", "RestClientIoSseObservableStartOperation", "handleResponseStart"):
        "a connector of the client itself, on its manager",
}

# the calls that the constructor bodies of the subclasses of RestClientIo may make without a request: a request in the
# constructor body of a subclass is made with constructorLogin(), which masks its exceptions with the URL path mask
# that the client has from its construction (url_path_mask_source); the other calls are listed with what they do
CONSTRUCTOR_CALLS = {
    "constructorLogin": "the login of the constructor, whose exceptions are masked",
    "initClient": "the construction of RestClientIo, whose exceptions are masked",
    "setAssumedEncoding": "sets an option", "setConnectionPath": "sets an option", "setHeaders": "sets an option",
    "addDefaultHeaders": "sets an option", "setLinkedInVersion": "sets an option", "setToken": "sets an option",
    "setProtocol": "sets an option", "setURL": "sets an option", "setSendEncoding": "sets an option",
    "setApi": "sets an option",
    "getUrl": "returns the URL", "getOptions": "returns options", "getValidator": "returns the schema validator",
    "getString": "returns a string", "getProjectPath": "parses a URL", "getApiSettings": "computes options",
    "getCredentials": "reads options", "resolveVersion": "reads options", "isContentUrl": "parses a URL",
    "initModel": "reads options", "parse_url": "parses a URL",
    "getCredentialTlsOptions": "returns the TLS options of a credential exchange",
    "normalizeTransportUrl": "rewrites the scheme of a URL", "AsyncJobPoller": "creates a poller, which makes no "
    "request in its constructor (its callbacks run later, through the request methods of the client)",
    "AutoWriteLock": "takes a lock",
}
# a call of a method of another object that makes a request
OTHER_REQUEST_RE = re.compile(r"\.\s*(\w*[Rr]equest\w*|rest[A-Z]\w*|connect|checkLogin|login\w*|send\w*)\s*\(")
# a call of a function or of a method of the object itself
CALL_RE = re.compile(r"(?<![\w.])(?:self\s*\.\s*)?(?:new\s+)?(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\s*\(")
NOT_CALLS = {"if", "while", "for", "foreach", "switch", "return", "in", "string", "int", "bool", "sub", "inlist",
             "sprintf", "replace", "exists", "elements", "keys", "remove", "delete", "cast"}


def strip_closures(body):
    """Removes the bodies of the closures of a method body, which do not run when the method does"""
    out = ""
    i = 0
    while True:
        m = re.compile(r"\bsub\s*\([^)]*\)\s*\{").search(body, i)
        if not m:
            return out + body[i:]
        out += body[i:m.start()]
        depth = 0
        j = m.end() - 1
        while j < len(body):
            if body[j] == "{":
                depth += 1
            elif body[j] == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        i = j + 1


def rest_client_io_classes(files):
    """Returns the names of the classes derived from RestClientIo"""
    parents = {}
    for path in files:
        for name, ps in scan(path)[0].items():
            parents.setdefault(name, set()).update(ps)

    def derives(name, seen=()):
        if name == "RestClientIo":
            return True
        if name in seen:
            return False
        return any(derives(p, seen + (name,)) for p in parents.get(name, ()))

    return {n for n in parents if n != "RestClientIo" and derives(n)}


def find_constructor_requests(files, root=QLIB):
    """Returns the calls in the constructor bodies of the subclasses of RestClientIo that may make a request without
    constructorLogin()"""
    classes = rest_client_io_classes(files)
    found = []
    for path in files:
        rel = path.relative_to(root).as_posix()
        for cls, method, line, body in scan(path)[2]:
            if cls not in classes or method != "constructor":
                continue
            # a declaration with constructor arguments creates an object of its type
            body = re.sub(r"\b([A-Z][\w:]*)(?:<[^>;]*>)?\s+[a-z_]\w*\s*\(", r"new \1(", strip_closures(body))
            calls = sorted({m.group(1) for m in CALL_RE.finditer(body)} - NOT_CALLS - set(CONSTRUCTOR_CALLS))
            calls += sorted({m.group(1) for m in OTHER_REQUEST_RE.finditer(body)})
            for call in calls:
                found.append(f"qlib/{rel}:{line}: {cls}::constructor(): {call}()")
    return found


_scans = {}


def scan(path):
    """Returns lent.scan() of a source in which the url_path_mask_source option is a token, and its stripped lines"""
    if path not in _scans:
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d) / path.name
            src = path.read_text(errors="replace")
            src = re.sub(r"[\"']url_path_mask_source[\"']", OPTION_TOKEN, src)
            src = re.sub(r"\.url_path_mask_source\b", "." + OPTION_TOKEN, src)
            tmp.write_text(src)
            _scans[path] = lent.scan(tmp) + (strip_code(src).split("\n"),)
    return _scans[path]


def qlib_sources(root=QLIB):
    return sorted(p for p in root.rglob("*.q[mc]") if p.is_file())


def call_args(stmt, start):
    """Returns the top-level arguments of the call whose opening parenthesis is at start"""
    args = []
    depth = 0
    cur = ""
    for c in stmt[start + 1:]:
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                break
            depth -= 1
        if c == "," and depth == 0:
            args.append(cur)
            cur = ""
            continue
        cur += c
    if cur.strip():
        args.append(cur)
    return [a.strip() for a in args]


def method_text(lines, line, body, method):
    """Returns the header of a method (its parameters and, for a constructor, the arguments of the base class
    constructors) and its body, separated by a semicolon"""
    start = line - 1
    while start > 0 and (method + "(") not in lines[start]:
        start -= 1
    header = "\n".join(lines[start:line])
    return header, header + ";" + body


def inheriting_classes(files):
    """Returns the classes whose constructors use the mechanism: class -> the index of the constructor parameter
    that gives the source (the option is set only when it is given), or -1 if the option is always set"""
    rv = {}
    for path in files:
        result = scan(path)
        lines = result[3]
        for cls, method, line, body in result[2]:
            if method != "constructor":
                continue
            header, text = method_text(lines, line, body, "constructor")
            if not MECHANISM_RE.search(text):
                continue
            m = re.search(OPTION_TOKEN + r"\s*:\s*(\w+)", text)
            params = call_args(header, header.index("constructor(") + len("constructor"))
            names = [re.findall(r"(\w+)\s*(?:=.*)?$", p)[0] if re.findall(r"(\w+)\s*(?:=.*)?$", p) else ""
                     for p in params]
            idx = names.index(m.group(1)) if m and m.group(1) in names else -1
            # a class with several constructors needs the source in every one of them that uses it
            rv[cls] = max(rv.get(cls, -1), idx)
    return rv


def creation_satisfied(stmt, inheriting):
    """Returns True if every object that the statement creates is of a class whose constructor sets the option, with
    the parameter that gives the source supplied"""
    found = False
    for m in CREATED_RE.finditer(stmt):
        name = (m.group(1) or m.group(2)).split("::")[-1]
        if name not in inheriting:
            return False
        paren = stmt.find("(", m.start() + len(m.group(0)) - 1)
        if paren < 0 or len(call_args(stmt, paren)) <= inheriting[name]:
            return False
        found = True
    return found


KEYWORDS = {"if", "while", "for", "foreach", "switch", "return", "case", "else", "on_error", "on_exit", "try",
            "catch", "throw", "rethrow", "new", "cast", "do"}


def assigned_var(stmt, with_decl_args):
    """Returns the variable that a statement assigns (=, +=) or declares (with constructor arguments, if
    with_decl_args), from the first line of the statement that does so"""
    pat = r"\s*(?:[A-Za-z_][\w:]*(?:<[^>;]*>)?\s+)?(\w+)\s*(?:\+?=(?!=)" + (r"|\(" if with_decl_args else "") + ")"
    for ln in stmt.split("\n"):
        ln = ln.lstrip("{} \t")
        m = re.match(pat, ln)
        if m and m.group(1) not in KEYWORDS and not re.match(r"\s*(?:\w+\s+)?(?:" + "|".join(KEYWORDS) + r")\b", ln):
            return m.group(1)
    return None


def find_unmasked(files, root=QLIB, allowed=ALLOWED):
    """Returns the derivation sites without the mechanism, and the entries of the allowed list that are not found

    Every statement of a method that creates an object (or calls a create...Client() factory) from the options, the
    URL or the manager of another object, directly or through a variable assigned from them, must be masked: the
    statement gives the option, uses a variable that the option is set in, creates only classes that set it (with
    the source supplied), or creates the object in a variable that inheritUrlPathMaskFrom() is called on.
    """
    inheriting = inheriting_classes(files)
    found = []
    seen = set()
    for path in files:
        rel = path.relative_to(root).as_posix()
        result = scan(path)
        lines = result[3]
        for cls, method, line, body in result[2]:
            text = method_text(lines, line, body, method or "")[1]
            stmts = text.split(";")
            # the variables assigned from the options, the URL or the manager of another object
            tainted = set()
            for st in stmts:
                # a copy made with copyWithUrl() has the mask of the client
                if (DERIVE_RE.search(st) or URL_RE.search(st)) and not COPY_RE.search(st):
                    v = assigned_var(st, False)
                    if v:
                        tainted.add(v)
            masked_vars = set(re.findall(r"(\w+)\s*\." + OPTION_TOKEN + r"\s*=", text))
            masked_vars |= {assigned_var(st, False) for st in stmts if OPTION_TOKEN in st} - {None}
            inherited_vars = set(re.findall(r"(\w+)\s*\.\s*inheritUrlPathMaskFrom\s*\(", text))
            unmasked = []
            for st in stmts:
                if not (CREATE_RE.search(st) or FACTORY_RE.search(st)):
                    continue
                # the variable that the statement assigns is not one that it creates the object from
                own = assigned_var(st, True)
                used = [v for v in tainted if v != own and re.search(r"\b" + v + r"\b", st)]
                if not (DERIVE_RE.search(st) or URL_RE.search(st) or used) or COPY_RE.search(st):
                    continue
                if OPTION_TOKEN in st or any(re.search(r"\b" + v + r"\b", st) for v in masked_vars):
                    continue
                if creation_satisfied(st, inheriting):
                    continue
                target = assigned_var(st, True)
                if target and target in inherited_vars:
                    continue
                unmasked.append(st)
            if not unmasked:
                continue
            key = (rel, cls, method)
            if key in allowed:
                seen.add(key)
                continue
            found.append(f"qlib/{rel}:{line}: {cls}::{method}()")
    return found, sorted(set(allowed) - seen)


class DerivedClientUrlPathMaskTest(unittest.TestCase):
    maxDiff = None

    def test_derived_clients_get_the_mask(self):
        found, stale = find_unmasked(qlib_sources())
        self.assertEqual([], found, "create the client with the url_path_mask_source option of RestClientIo, or "
                         "give it the mask with RestClientIo::inheritUrlPathMaskFrom()")
        self.assertEqual([], stale, "entries of ALLOWED that the scan no longer finds")

    def test_known_sites_are_found(self):
        # the scan sees the sites that derive clients, which use the mechanism
        files = qlib_sources()
        found, _ = find_unmasked(files, allowed={})
        sites = {f.split(": ", 1)[1] for f in found}
        self.assertEqual({"{}::{}()".format(cls, method) for _f, cls, method in ALLOWED}, sites)
        mechanism = set()
        for path in files:
            for cls, method, _line, body in scan(path)[2]:
                if MECHANISM_RE.search(body):
                    mechanism.add(f"{cls}::{method}()")
        for site in ("LinkedInDataProviderBase::getRestClientForGenericCallImpl()",
                     "LinkedInDataProviderBase::getUploadClient()",
                     "LinkedInOrganizationsDataProviderBase::getRestClientForGenericCallImpl()",
                     "GoogleCloudStorageDataProviderBase::getRestClientForGenericCallImpl()",
                     "GoogleDocumentAiDataProviderCommon::recreateClient()",
                     "DiscordDataProviderBase::getAsyncClient()",
                     "ServiceNowRestDataProviderBase::getAsyncClient()",
                     "CdsRestDataProviderBase::getAsyncClient()",
                     "FhirRestDataProviderBase::getAsyncClient()",
                     "EmpathicBuildingDataProviderBase::getAsyncClient()",
                     "RestIoSupport::getAsyncClient()",
                     "RestClientSyncSseStream::constructor()",
                     "AnthropicSseStream::constructor()",
                     "BedrockEndpointRestClientIo::constructor()"):
            self.assertIn(site, mechanism)
        self.assertIn("BedrockEndpointRestClientIo", inheriting_classes(files))

    def test_constructor_requests_are_masked(self):
        # a subclass constructor makes a request only through constructorLogin()
        files = qlib_sources()
        self.assertEqual([], find_constructor_requests(files), "make the request of a constructor with "
                         "constructorLogin(), or list a call that makes no request in CONSTRUCTOR_CALLS")
        classes = rest_client_io_classes(files)
        self.assertIn("EmpathicBuildingRestClientIo", classes)
        self.assertIn("LlamaParseRestClientIo", classes)
        self.assertGreater(len(classes), 100)
        src = strip_code((QLIB / "EmpathicBuildingDataProvider/EmpathicBuildingRestConnection.qc").read_text())
        self.assertIn("constructorLogin();", src)

    def test_detects_constructor_request(self):
        # a fail-first check of the constructor scan
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "Y.qc").write_text("""
public class YClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        setConnectionPath("/x");
        checkLogin();
    }
}

public class YOtherIo inherits YClientIo {
    constructor(hash<auto> opts) : YClientIo(opts) {
        mgr.request(new YReq());
        code c = sub () { restGet("/x"); };
        constructorLogin();
    }
}

public class YNotRest {
    constructor() {
        checkLogin();
    }
}
""")
            self.assertEqual(["qlib/Y.qc:3: YClientIo::constructor(): checkLogin()",
                              "qlib/Y.qc:10: YOtherIo::constructor(): YReq()",
                              "qlib/Y.qc:10: YOtherIo::constructor(): request()"],
                             find_constructor_requests(qlib_sources(root), root))

    def test_mask_not_given_out(self):
        # no method copies the mask to another object, and the getter of RestClientIo is private:internal
        for path in qlib_sources():
            src = strip_code(path.read_text(errors="replace"))
            self.assertFalse("copyUrlPathMaskTo" in src, str(path))
        src = strip_code((QLIB / "RestClientIo.qm").read_text())
        self.assertRegex(src, r"private:internal \*code<string\(string\)> getUrlPathMask\(\)")
        self.assertRegex(src, r"final inheritUrlPathMaskFrom\(object source\)")

    def test_detects_new_site(self):
        # a fail-first check of the scanner on sources with derivation sites with and without the mechanism
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "X.qc").write_text("""
public class XProvider {
    #! getConstructorOptions() in a comment
    static XClientIo bad(XClient rest) {
        XClientIo rv(rest.getConstructorOptions());
        return rv;
    }

    static XClientIo badOpts(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions();
        opts.token = "t";
        return new XClientIo(opts);
    }

    XClientIo badUrl() {
        return new XClientIo({"url": rest.getUrl()});
    }

    XClientIo badMgr() {
        return new XClientIo({"url": "x"}, rest.getConnectionManager());
    }

    static XClientIo good(XClient rest) {
        XClientIo rv(rest.getConstructorOptions() + {"url_path_mask_source": rest});
        return rv;
    }

    static XClientIo goodLater(XClient rest) {
        XClientIo rv(rest.getConstructorOptions());
        rv.inheritUrlPathMaskFrom(rest);
        return rv;
    }

    static XRouter router(XClientIo rest) {
        return new XRouter(rest.getConstructorOptions(), rest.getConnectionManager(), rest);
    }

    string notCreating() {
        return rest.getUrl();
    }

    # every creation in a method is checked, not only the first one
    list<XClientIo> badSecond(XClient rest) {
        XClientIo a(rest.getConstructorOptions() + {"url_path_mask_source": rest});
        XClientIo b(rest.getConstructorOptions());
        return (a, b);
    }

    # a class that sets the option only when a source is given needs the source
    static XCond badCond(XClientIo rest) {
        return new XCond(rest.getConstructorOptions(), rest.getConnectionManager());
    }

    static XCond goodCond(XClientIo rest) {
        return new XCond(rest.getConstructorOptions(), rest.getConnectionManager(), rest);
    }
}

public class XCond {
    constructor(hash<auto> opts, object mgr, *object source)
            : XClientIo(opts + (source ? {"url_path_mask_source": source} : {}), mgr) {
    }
}

public class XRouter {
    constructor(hash<auto> opts, object mgr, object src) : XClientIo(opts + {"url_path_mask_source": src}, mgr) {
    }
}
""")
            files = qlib_sources(root)
            found, stale = find_unmasked(files, root, {})
            self.assertEqual(["qlib/X.qc:4: XProvider::bad()", "qlib/X.qc:9: XProvider::badOpts()",
                              "qlib/X.qc:15: XProvider::badUrl()", "qlib/X.qc:19: XProvider::badMgr()",
                              "qlib/X.qc:43: XProvider::badSecond()", "qlib/X.qc:50: XProvider::badCond()"], found)
            self.assertEqual([], stale)
            # an allowed entry that is not found is reported
            self.assertEqual([("X.qc", "XProvider", "gone")],
                             find_unmasked(files, root, {("X.qc", "XProvider", "gone"): "reason"})[1])


if __name__ == "__main__":
    unittest.main()
