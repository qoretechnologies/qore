#!/usr/bin/env python3
"""A qlib client that creates an HTTP client from a selection of its caller's options keeps the TLS options (qore#9124)

A client or connection of qlib that creates its own HTTP client or connection manager (an ``HTTPClient``,
``RestClient``, ``RestClientIo``, ``HttpClientConnectionManager`` or one of their subclasses) from a hash literal, a
slice or a copy of a list of keys of its caller's options drops every option that the selection does not name: a
pinned certificate, a private CA, a trust store or a client certificate that the caller gave was silently ignored, and
the client connected without them (qore#9124).

This check finds the construction sites of those classes in ``qlib`` (comments removed) whose options argument, or the
variable that it is assigned from in the same function (one assignment back), is such a selection, and fails it.  A
site whose argument adds a hash to the selection is not a selection: the caller's own hash (a parameter,
``getConnectionOptions()``) passes the options through, and a helper result gives the TLS options:

- ``http_client_tls_client_options()`` (HttpClientIo), which checks the options of ``HttpClientTlsOptions``
- ``HttpConnection::getAsyncTlsManagerOptions()`` (ConnectionProvider), which converts them for a connection manager

A key picked from a helper result in a selection is still a selection.  A site that connects to a fixed internal
target with no options of a caller declares, on a line of its own just above the construction (at most 5 lines),

    # tls-options: none - <why>

The sites that are still to be converted are listed in ``qlib-tls-client-options-known.txt`` by file and function;
one line per site, so a function with two sites has two lines.  The list shrinks: an entry that no longer fails is an
error, so that it is removed when its site is fixed, a new site of a listed function fails, and the number of entries
is pinned (``KNOWN_SIZE``).  An entry is added only for a site of existing code that an improvement of the check
newly detects and that is deliberate or still to convert, with a comment above it that gives the reason, and
``KNOWN_SIZE`` is raised with it; a new site is fixed instead.

The check reads the source text and follows the helpers that build the options (at most ``HELPER_DEPTH`` deep): a
function or method called by its name (also ``self.name()``), looked up in the class of the site and then in the file,
and a static method called by its class (``Class::name()``, also with a namespace) when the file defines the class.  A
helper of another file (ex: an inherited method or a function of another module) is not followed, nor are options
built in a way that the check does not recognize, so a module author keeps to the rule in those as well.  Known
limits: a selection to
which any hash other than a literal or a slice is added (a local variable, the result of a call) counts as passing
the caller's options through; a selection is followed back one assignment only (``a = {...}; b = a;`` passes), and
only the first assignment of a variable decides; a list of keys in a variable (``opts{keys}``, ``opts.(keys)``) is
not seen as a slice; a single key of the caller's options is seen only as ``x.url`` or ``x.<name>_url`` (not
``x{"url"}`` nor a local variable that holds it), and ``self.url`` counts as one.

A second rule covers the URLs that a login or token response gives a client (ex: the instance URL of Salesforce, the
account of NetSuite, the environment of CDS): such a URL is another origin, which a client reaches without the TLS
settings that apply only to its configured origin (a verification opt-out, a pin, a client certificate; qore#9124), so
a login-response hook (``LOGIN_HOOKS``) of a qlib class, a method that points a client at a URL that a login response
gave outside the hooks (``LOGIN_VALUE_ROOTS``), and the methods of its class that they call (at most
``LOGIN_HOOK_DEPTH`` deep), do not point a client at a URL with ``setURL()`` or ``copyWithUrl()``, which take the URL
for one that the user gave, but with ``setServerGivenURL()``, ``setDerivedURL()`` or ``copyForOtherOrigin()`` of
RestClient (or a method of the module built on them).  The modules that implement that mechanism
(``LOGIN_URL_IMPL``) restore the URL that the user gave in their hooks and are not checked.  A call that sets a URL of
the configured origin (ex: a fixed path on the host of the client's URL) declares, on the line directly above the
call,

    # login-url: configured origin - <why>

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import collections
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"
KNOWN = Path(__file__).resolve().parent / "qlib-tls-client-options-known.txt"
#: the number of entries of the known list, which only shrinks: when a site is fixed, remove its entry and lower it
KNOWN_SIZE = 2

#: the classes whose construction from a selection of options drops the TLS options; their subclasses in the scanned
#: sources are added
BASES = ("HTTPClient", "RestClient", "RestClientIo", "HttpClientConnectionManager", "WebSocketClient",
    "JsonRpcClient", "JsonRpcClientIo", "YamlRpcClient", "YamlRpcClientIo", "XmlRpcClient", "SoapClient",
    "DataStreamClient", "DataStreamClientIo", "ServerSentEventClient", "ServerSentEventClientIo", "McpClient",
    "A2aClient", "ConnectClient", "ServerSentEventClientDataProvider", "WebSocketClientDelayedDataProvider",
    "SmtpClient")


#: an exemption of a site that connects to a fixed target with no options of a caller
MARKER = re.compile(r"^\s*# tls-options: none - \S(?:.*\S)?$")
#: any line that looks like an exemption, which must then be one
ANY_MARKER = re.compile(r"^\s*#+\s*tls[-_ ]?options\s*:", re.IGNORECASE)
#: how many lines above a site its exemption may be
MARKER_RANGE = 5

#: the hooks of the login and token responses of a client, of a connection and of a polling operation
LOGIN_HOOKS = ("setOAuth2LoginInfo", "getUpdateOptionsAfterLogin", "gotOAuth2LoginInfo", "loginIntern",
    "processOAuth2TokenResponseImpl", "processOAuth2TokenResponse")
#: the methods that point a client at a URL that a login response gave, outside the hooks: checked as the hooks are
#: (the instance URL of Salesforce: the API client of SalesforceRestClientIo, and useInstanceUrl() of the polling ping)
LOGIN_VALUE_ROOTS = ("getApiClient", "useInstanceUrl")
#: how deep the methods of the class that a hook calls are followed
LOGIN_HOOK_DEPTH = 2
#: the modules that implement the URLs of other origins: their hooks restore the URL that the user gave
LOGIN_URL_IMPL = ("RestClient.qm", "RestClientIo.qm")
#: a call that points a client at a URL as at one that the user gave
USER_URL_CALL = re.compile(r"(?<![\w:])(?:(?:self|[a-z_]\w*)\s*\.\s*)?(?P<call>setURL|copyWithUrl)\s*\(")
#: a call of a method of the same object by its name
SELF_CALL = re.compile(r"(?<![\w:.])(?:self\s*\.\s*)?(?P<name>[a-zA-Z_]\w*)\s*\(")
#: an exemption of a call that sets a URL of the configured origin in a login-response hook
LOGIN_URL_MARKER = re.compile(r"^\s*# login-url: configured origin - \S(?:.*\S)?$")
#: any line that looks like such an exemption, which must then be one
ANY_LOGIN_URL_MARKER = re.compile(r"^\s*#+\s*login[-_ ]?url\s*:", re.IGNORECASE)
#: how many lines above a call its exemption may be: the line directly above it
LOGIN_URL_MARKER_RANGE = 1

#: a class declaration with its parents
INHERITS = re.compile(r"\bclass\s+(\w+)\s+inherits\s+([^{]+)\{")
#: the header of a function or method
FUNC_HEADER = re.compile(r"^\s{0,8}(?:(?:public|private|private:internal|static|synchronized|abstract|final|"
    r"deprecated)\s+)*(?:[\w:<>*!, ]+\s+)?(?:sub\s+)?(?P<name>\w+)\s*\([^;]*\)\s*(?::[^{;]*)?\{\s*$")
#: control statements, which look like function headers
CONTROL = re.compile(r"^\s*(?:if|while|for|foreach|switch|catch|return|else|try|do)\b")


def strip_comments(src):
    """Returns the source with its comments blanked out and its line structure kept"""
    out = []
    in_block = False
    for line in src.split("\n"):
        if in_block:
            end = line.find("*/")
            if end < 0:
                out.append("")
                continue
            in_block = False
            line = " " * (end + 2) + line[end + 2:]
        res = []
        quote = None
        i = 0
        while i < len(line):
            c = line[i]
            if quote:
                res.append(c)
                if c == "\\" and i + 1 < len(line):
                    res.append(line[i + 1])
                    i += 2
                    continue
                if c == quote:
                    quote = None
            elif c in "\"'":
                quote = c
                res.append(c)
            elif c == "#":
                break
            elif line.startswith("/*", i):
                end = line.find("*/", i + 2)
                if end < 0:
                    in_block = True
                    break
                res.append(" " * (end + 2 - i))
                i = end + 2
                continue
            else:
                res.append(c)
            i += 1
        out.append("".join(res))
    return "\n".join(out)


def balanced(text, start):
    """Returns the text between the bracket at start and the bracket that closes it"""
    depth = 0
    quote = None
    i = start
    while i < len(text):
        c = text[i]
        if quote:
            if c == "\\":
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                return text[start + 1:i]
        i += 1
    return text[start + 1:]


def split_args(args):
    """Splits an argument list at its top-level commas"""
    rv = []
    depth = 0
    quote = None
    cur = []
    i = 0
    while i < len(args):
        c = args[i]
        if quote:
            if c == "\\" and i + 1 < len(args):
                cur.append(args[i:i + 2])
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            rv.append("".join(cur).strip())
            cur = []
            i += 1
            continue
        cur.append(c)
        i += 1
    if "".join(cur).strip():
        rv.append("".join(cur).strip())
    return rv


def family(sources):
    """Returns the classes of BASES and their subclasses in the sources"""
    parents = {}
    for text in sources.values():
        for m in INHERITS.finditer(text):
            names = re.sub(r"\b(?:public|private:internal|private)\b", "", m.group(2)).split(",")
            parents.setdefault(m.group(1), set()).update(n.strip().split("::")[-1] for n in names)
    rv = set(BASES)
    changed = True
    while changed:
        changed = False
        for cls, ps in parents.items():
            if cls not in rv and ps & rv:
                rv.add(cls)
                changed = True
    return rv


def site_regex(classes):
    names = "|".join(sorted(classes, key=len, reverse=True))
    return re.compile(r"\bnew\s+(?:\w+::)*(?:" + names + r")\s*\("
        r"|(?<![\w:.])(?:\w+::)*(?:" + names + r")\s+[a-z_]\w*\s*\(")


#: how many lines a function header can take (ex: a signature wrapped after a parameter)
HEADER_LINES = 4


def header_at(lines, i):
    """Returns the index of the first line and the match of the function header that ends with the line at i, or None;
    a header can be wrapped over HEADER_LINES lines, which hold no statement"""
    if not lines[i].rstrip().endswith("{"):
        return None
    for k in range(0, min(HEADER_LINES, i + 1)):
        first = lines[i - k]
        if k and (first.rstrip().endswith((";", "{", "}")) or not first.strip()):
            return None
        if CONTROL.match(first):
            return None
        # the base class initialization of a constructor continues its header
        if first.lstrip().startswith(":"):
            continue
        joined = first.rstrip() + "".join(" " + line.strip() for line in lines[i - k + 1:i + 1])
        m = FUNC_HEADER.match(joined)
        if m:
            return i - k, m
    return None


def enclosing_function(lines, index):
    """Returns the index of the first header line of the function around the line at index, the function's name and
    the index of the header line that opens its body"""
    for i in range(index, -1, -1):
        h = header_at(lines, i)
        if h:
            return h[0], h[1].group("name"), i
    return 0, "<top>", 0


#: a hash literal or a hashdecl literal
LITERAL = re.compile(r"^(?:<[\w:]+>\s*)?\{.*\}$|^hash<[\w:]+>\s*\(\s*\{.*\}\s*\)$", re.S)
#: a slice of a hash by a list of keys: a list, a constant or more than one string, as h{...} or h.(...)
SLICE = re.compile(r"^[\w.()]+\s*\{\s*(?:\(|(?:\w+::)*[A-Z]\w*\s*\}|\"[^\"]*\"\s*,)"
    r"|^\w+(?:\.\w+)*\s*\.\s*\(\s*(?:(?:\w+::)*[A-Z]\w*\s*\)|\"[^\"]*\"\s*,)", re.S)
#: the URL of the caller's options as the only argument of the construction, as new A2aClient(options.url): a client
#: created with no options
ONE_KEY = re.compile(r"^[a-z_]\w*\.(?:url|\w*_url)$")
#: the TLS client options as the "ssl" option of a ConnectClient, which takes them as a hash of their own; only the
#: result of a function that checks or converts them counts
NESTED_TLS = re.compile(r"\"ssl\"\s*:\s*(?:\w+::)*(?:http_client_tls_client_options|getAsyncTlsManagerOptions)\s*\(")
#: functions whose result is the options that they are given, with others added
WRAPPERS = re.compile(r"^(?:\w+::)*(?:rest_service_tls_options|cast<[^>]*>)\s*\(", re.S)


#: methods of a connection whose result is the options that they are given, all of them, with the values of the
#: environment variables that the file locations refer to
SAME_OPTIONS = re.compile(r"^(?:self\s*\.\s*)?(?:bindEnvReferences|getOptionsWithEnvValues)\s*\(")


def split_terms(expr):
    """Splits an expression at its top-level + operators"""
    rv = []
    depth = 0
    quote = None
    cur = []
    i = 0
    while i < len(expr):
        c = expr[i]
        if quote:
            if c == "\\" and i + 1 < len(expr):
                cur.append(expr[i:i + 2])
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{<" and not (c == "<" and depth == 0 and not re.match(r"<[\w:]+>", expr[i:])):
            depth += 1
        elif c in ")]}>" and depth > 0 and not (c == ">" and expr[i - 1] == "-"):
            depth -= 1
        elif c == "+" and depth == 0 and expr[i + 1:i + 2] != "=":
            rv.append("".join(cur).strip())
            cur = []
            i += 1
            continue
        cur.append(c)
        i += 1
    rv.append("".join(cur).strip())
    return rv


#: a call of a function or method of the source by its unqualified name, or of a static method by its class
#: (``Class::helper()``, also with a namespace), which can build the options
CALL = re.compile(r"^(?:self\s*\.\s*|(?:\w+\s*::\s*)*(?P<cls>[a-zA-Z_]\w*)\s*::\s*)?(?P<name>[a-zA-Z_]\w*)\s*\(")
#: how many helpers deep a call is followed
HELPER_DEPTH = 3


def function_bodies(text, name):
    """Returns the bodies of the functions and methods of the name in the source text"""
    rv = []
    offset = 0
    lines = text.split("\n")
    for i, line in enumerate(lines):
        h = header_at(lines, i)
        if h and h[1].group("name") == name:
            # a function that returns a hashdecl that is not of options (ex: of credentials) gives no options
            t = re.search(r"\bhash<(?:\w+::)*(\w+)>\s*" + name + r"\s*\(", h[1].group(0))
            if not t or t.group(1) == "auto" or t.group(1).endswith("Options"):
                rv.append(balanced(text, offset + line.rstrip().rfind("{")))
        offset += len(line) + 1
    return rv


#: a class header
CLASS_HEADER = re.compile(r"^[ \t]*(?:(?:public|private|final|abstract)\s+)*class\s+\w+[^;{\n]*\{[ \t]*$", re.M)


class Source:
    """The source of a site: the body of its class (or the file, outside of a class), where its helpers are looked
    up first, and the file"""

    def __init__(self, file, scope=None):
        self.file = file
        self.scope = scope if scope is not None else file

    def bodies(self, name, cls=None):
        """Returns the bodies of the helpers of the name: those of the class, else those of the file; with a class
        name, those of the class of the name in the file, if it has one"""
        if cls is not None:
            m = re.search(r"^[ \t]*(?:(?:public|private|final|abstract)\s+)*class\s+" + re.escape(cls)
                + r"\b[^;{\n]*\{[ \t]*$", self.file, re.M)
            if not m:
                return []
            start = m.end() - 1
            while self.file[start] != "{":
                start -= 1
            return function_bodies(balanced(self.file, start) or "", name)
        return function_bodies(self.scope, name) or function_bodies(self.file, name)


def class_body(text, pos):
    """Returns the body of the innermost class of the text around the position, or None"""
    rv = None
    for m in CLASS_HEADER.finditer(text):
        start = m.end() - 1
        while text[start] != "{":
            start -= 1
        if start > pos:
            break
        body = balanced(text, start)
        if pos <= start + len(body) + 1:
            rv = body
    return rv


def helper_selection(expr, src, depth=0):
    """Returns True if the expression is a call of a helper of the source (ex: buildRestOptions()) that returns a
    selection of options on any of its paths; a call that the source does not define (ex: of another module) is not
    followed"""
    m = CALL.match(expr)
    if not m or src is None or depth >= HELPER_DEPTH or balanced(expr, m.end() - 1) is None:
        return False
    # the call must be the whole expression
    if len(m.group(0)) + len(balanced(expr, m.end() - 1)) + 1 != len(expr):
        return False
    # a path of a helper (of the class of the site, else of the file, or of the class that a static call names, if
    # the file defines it) that returns a selection drops the options
    for body in src.bodies(m.group("name"), m.group("cls")):
        for r in re.finditer(r"\breturn\s+([^;]+);", body):
            ret = r.group(1).strip()
            if is_selection(ret, src, depth + 1) or (re.match(r"^[a-z_]\w*$", ret)
                    and declared_selection(body[:r.start()], ret, src, depth + 1)):
                return True
    return False


def is_selection(expr, text=None, depth=0):
    """Returns True if the expression is a selection of options: literals and slices only, which a hash of the
    caller added to it (a + b) is not; with the source text, the call of a helper of the source that returns a
    selection is one too"""
    expr = expr.strip()
    if not expr:
        return False
    m = WRAPPERS.match(expr)
    if m and expr.endswith(")"):
        return is_selection(balanced(expr, m.end() - 1), text, depth)
    terms = split_terms(expr)
    return all(term_is_selection(t, text, depth) for t in terms)


def term_is_selection(term, text, depth):
    """Returns True if a term of an expression is a selection of options (see is_selection())"""
    m = SAME_OPTIONS.match(term)
    if m:
        # a slice of the result is a slice of the options; the result as it is is a selection if its argument is one
        args = balanced(term, m.end() - 1)
        rest = term[m.end() + len(args) + 1:].strip()
        if not rest:
            return is_selection(args, text, depth)
        term = "opts" + rest
    return bool(SLICE.match(term) or (LITERAL.match(term) and not NESTED_TLS.search(term))
        or helper_selection(term, text, depth))


def declared_selection(func_text, var, text=None, depth=0):
    """Returns True if the variable is a selection in the function text: declared or assigned as one, or declared
    empty and filled in key by key"""
    v = re.escape(var)
    # options of the caller added to it pass them through: var += expr;
    for m in re.finditer(r"(?:^|[\s;(])" + v + r"\s*\+=\s*", func_text):
        end = func_text.find(";", m.end())
        if not is_selection(func_text[m.end():end if end >= 0 else None], text, depth):
            return False
    # T var = expr; var = expr; (a later assignment can add the caller's options: rest_service_tls_options(var + tls))
    assigned = False
    for m in re.finditer(r"(?:^|[\s;(])" + v + r"\s*=\s*(?!=)", func_text):
        end = func_text.find(";", m.end())
        expr = func_text[m.end():end if end >= 0 else None]
        if not is_selection(expr, text, depth):
            return False
        assigned = True
    if assigned:
        return True
    # T var(expr); T var();
    m = re.search(r"\bhash<[\w:]+>\s+" + v + r"\s*\(", func_text)
    if m:
        args = balanced(func_text, m.end() - 1).strip()
        return not args or is_selection(args, text, depth)
    # T var; (filled in key by key)
    if re.search(r"(?:\*?\bhash(?:<[\w:]+>)?|\bauto)\s+" + v + r"\s*;", func_text):
        return True
    return False


def selection_args(call_args, func_text, text=None):
    """Returns True if an argument of the call is a selection of options, or if the only argument is a key of the
    caller's options (a client created with no options)"""
    args = split_args(call_args)
    if len(args) == 1 and ONE_KEY.match(args[0]):
        return True
    for arg in args:
        if is_selection(arg, text):
            return True
        if re.match(r"^[a-z_]\w*$", arg) and declared_selection(func_text, arg, text):
            return True
    return False


def check_sources(sources, raw_sources):
    """Returns a list of (key, message) of the failing sites, and a list of errors of malformed exemptions

    @param sources a dict of display path -> source with comments removed
    @param raw_sources a dict of display path -> source
    """
    classes = family(sources)
    sites = site_regex(classes)
    failing = []
    errors = []
    for path, text in sorted(sources.items()):
        raw_lines = raw_sources[path].split("\n")
        for number, line in enumerate(raw_lines, 1):
            if ANY_MARKER.match(line) and not MARKER.match(line):
                errors.append("%s:%d: malformed exemption; expecting '# tls-options: none - <why>'" % (path, number))
        lines = text.split("\n")
        for m in sites.finditer(text):
            args = balanced(text, m.end() - 1)
            if not args.strip():
                continue
            index = text.count("\n", 0, m.start())
            start, name, brace = enclosing_function(lines, index)
            # what the function does before the site: a later assignment does not give the site any option
            before = text[sum(len(x) + 1 for x in lines[:start]):m.start()]
            if start or brace:
                # the brace that ends the header opens the body
                body_start = sum(len(x) + 1 for x in lines[:brace]) + lines[brace].rstrip().rfind("{") + 1
                before = text[body_start:m.start()]
            if not selection_args(args, before, Source(text, class_body(text, m.start()))):
                continue
            if any(MARKER.match(raw_lines[i]) for i in range(max(0, index - MARKER_RANGE), index + 1)):
                continue
            failing.append(("%s:%s" % (path, name), "%s:%d" % (path, index + 1)))
    return failing, errors


def class_functions(text, start, body):
    """Returns the functions of a class body: a list of (name, body start offset, body end offset)"""
    rv = []
    lines = body.split("\n")
    offset = start + 1
    for i, line in enumerate(lines):
        h = header_at(lines, i)
        if h:
            brace = offset + line.rstrip().rfind("{")
            fbody = balanced(text, brace)
            if fbody is not None:
                rv.append((h[1].group("name"), brace + 1, brace + 1 + len(fbody)))
        offset += len(line) + 1
    return rv


def check_login_urls(sources, raw_sources):
    """Returns a list of the calls of setURL() and copyWithUrl() in the login-response hooks of the classes of the
    sources (and the methods of their classes that the hooks call), and a list of errors of malformed exemptions"""
    failing = []
    errors = []
    for path, text in sorted(sources.items()):
        if Path(path).name in LOGIN_URL_IMPL:
            continue
        raw_lines = raw_sources[path].split("\n")
        for number, line in enumerate(raw_lines, 1):
            if ANY_LOGIN_URL_MARKER.match(line) and not LOGIN_URL_MARKER.match(line):
                errors.append("%s:%d: malformed exemption; expecting '# login-url: configured origin - <why>'"
                    % (path, number))
        for m in CLASS_HEADER.finditer(text):
            cls = re.search(r"\bclass\s+(\w+)", m.group(0)).group(1)
            start = m.end() - 1
            while text[start] != "{":
                start -= 1
            body = balanced(text, start)
            if body is None:
                continue
            funcs = class_functions(text, start, body)
            names = {name for name, _, _ in funcs}
            hooks = {name for name in names if name in LOGIN_HOOKS or name in LOGIN_VALUE_ROOTS}
            todo = set(hooks)
            for _ in range(LOGIN_HOOK_DEPTH):
                found = set()
                for name, b, e in funcs:
                    if name in todo:
                        found.update(c.group("name") for c in SELF_CALL.finditer(text, b, e)
                            if c.group("name") in names)
                todo = found - hooks
                hooks |= found
            for name, b, e in funcs:
                if name not in hooks or name in ("setURL", "copyWithUrl"):
                    continue
                for c in USER_URL_CALL.finditer(text, b, e):
                    index = text.count("\n", 0, c.start())
                    if any(LOGIN_URL_MARKER.match(raw_lines[i])
                            for i in range(max(0, index - LOGIN_URL_MARKER_RANGE), index + 1)):
                        continue
                    where = "%s:%d: %s() in a login-response hook" % (path, index + 1, c.group("call"))
                    if where not in failing:
                        failing.append(where)
    return failing, errors


def read_known(path=KNOWN):
    """Returns the entries of the known list: file:function, one line per site (a function with two sites has two
    lines), # comments and group headers ignored"""
    rv = []
    for line in path.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            rv.append(line)
    return rv


def qlib_sources(root=QLIB):
    raw = {}
    for path in sorted(root.rglob("*")):
        if path.suffix in (".qm", ".qc") and path.is_file():
            raw[str(path.relative_to(root.parent))] = path.read_text(errors="replace")
    return {k: strip_comments(v) for k, v in raw.items()}, raw


def evaluate(sources, raw, known):
    """Returns the errors of the check: failing sites that the known list does not count, known entries that no longer
    fail, and malformed exemptions

    The known list has one entry per site: a function with more failing sites than entries has a new site, and one
    with fewer has a fixed one, whose entry is removed (the list only shrinks)."""
    failing, errors = check_sources(sources, raw)
    login_failing, login_errors = check_login_urls(sources, raw)
    errors += login_errors
    for where in login_failing:
        errors.append("%s: a URL of a login or token response is another origin; use setServerGivenURL(), "
            "setDerivedURL() or copyForOtherOrigin(), or declare '# login-url: configured origin - <why>' for a URL "
            "of the configured origin (qore#9124)" % where)
    failing_count = collections.Counter(key for key, _ in failing)
    known_count = collections.Counter(known)
    for key in sorted(known_count):
        if failing_count[key] < known_count[key]:
            errors.append("known entry no longer fails, remove it from %s: %s (%d listed, %d failing)"
                % (KNOWN.name, key, known_count[key], failing_count[key]))
    for key, where in failing:
        if failing_count[key] > known_count[key]:
            errors.append("%s: creates an HTTP client from a selection of its caller's options without the TLS "
                "client options; use http_client_tls_client_options() or HttpConnection::getAsyncTlsManagerOptions(), "
                "or declare '# tls-options: none - <why>' for a fixed target (qore#9124)" % where)
    return errors


class QlibTlsClientOptionsTest(unittest.TestCase):
    def test_qlib(self):
        sources, raw = qlib_sources()
        errors = evaluate(sources, raw, read_known())
        self.assertEqual([], errors, "\n" + "\n".join(errors))

    def test_known_size(self):
        # the list only shrinks: when a site is fixed, remove its entry and lower KNOWN_SIZE
        self.assertEqual(KNOWN_SIZE, len(read_known()), "the number of entries of %s changed; it may only shrink, "
            "with KNOWN_SIZE lowered with it" % KNOWN.name)

    def run_check(self, code, known=()):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "qlib"
            root.mkdir()
            (root / "T.qm").write_text(code)
            sources, raw = qlib_sources(root)
            return evaluate(sources, raw, list(known))

    def test_filtered_site_fails(self):
        code = '''
class C {
    constructor(string url, *hash<auto> opts) {
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
            "connect_timeout": opts.connect_timeout,
        };
        mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }
}
'''
        errors = self.run_check(code)
        self.assertEqual(1, len(errors), errors)
        self.assertIn("qlib/T.qm:8:", errors[0])
        # a literal, a slice and a key-list copy are selections
        for site in ('RestClient rc({"url": url, "timeout": opts.timeout});',
                'RestClient rc(opts{("url", "timeout")});',
                'RestClient rc(opts{KeyList});',
                # also of the result of a method that returns the options with the values of environment variables
                'RestClient rc(bindEnvReferences(opts){KeyList});',
                'RestClient rc(self.bindEnvReferences(opts).("url", "timeout"));',
                'RestClient rc({"url": url} + bindEnvReferences(opts).("timeout", "token"));',
                'RestClient rc(getOptionsWithEnvValues(opts{("url", "timeout")}));'):
            code = "class C {\n    constructor(*hash<auto> opts) {\n        %s\n    }\n}\n" % site
            self.assertEqual(1, len(self.run_check(code)), site)
        # that result as it is has all the options
        for site in ('RestClient rc(bindEnvReferences(opts));',
                'RestClient rc({"url": url} + bindEnvReferences(opts));'):
            code = "class C {\n    constructor(*hash<auto> opts) {\n        %s\n    }\n}\n" % site
            self.assertEqual([], self.run_check(code), site)
        # an empty hash filled in key by key is one
        code = '''
class C {
    m(*hash<auto> opts) {
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts();
        if (opts.protocol) {
            mgr_opts.protocol = opts.protocol;
        }
        mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # a subclass of a client class is found
        code = '''
class MyRest inherits RestClient {
}
class C {
    m(*hash<auto> opts) {
        MyRest rc({"url": opts.url});
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))

    def test_pass_through_passes(self):
        for site in ("RestClient rc(opts);", "RestClient rc({\"url\": url} + opts);",
                "HTTPClient hc(getConnectionOptions());", "RestClient rc(opts + {\"url\": url});"):
            code = "class C {\n    constructor(string url, *hash<auto> opts) {\n        %s\n    }\n}\n" % site
            self.assertEqual([], self.run_check(code), site)

    def test_nested_tls_options(self):
        # a ConnectClient takes the TLS client options as its "ssl" option
        src = '''
class C {
    private Connect::ConnectClient createClient() {
        return new Connect::ConnectClient(m_opts.url, codec, getClientOptions(m_opts));
    }

    static hash<Connect::ConnectClientOptions> getClientOptions(hash<auto> opts) {
        hash<Connect::ConnectClientOptions> rv = <Connect::ConnectClientOptions>{
            "protocol": opts.protocol,
            %s
        };
        return rv;
    }
}
'''
        self.assertEqual([], self.run_check(src % '"ssl": HttpClientIo::http_client_tls_client_options(opts.ssl),'))
        # without them, with a selection of them, or with them under another name, the site is reported
        for line in ("", '"ssl": {"ssl_verify_cert": opts.ssl_verify_cert},', '"ssl": True,',
                '"tls": HttpClientIo::http_client_tls_client_options(opts.ssl),'):
            errors = self.run_check(src % line)
            self.assertEqual(1, len(errors), (line, errors))

    def test_options_helper_followed(self):
        # options built by a helper of the source are followed (qore#9124: the embedders' buildRestOptions())
        helper = '''
class C {
    private hash<auto> buildRestOptions(*timeout t) {
        hash<auto!> opts = {
            "apikey": config.api_key,
        };
        if (t) {
            opts.timeout = t;
        }
        %s
        return opts;
    }

    private ensureRestClient() {
        rest_client = new RestClientIo(buildRestOptions());
    }

    private pickRestClient(*timeout t) {
        hash<auto> opts = buildRestOptions(t);
        return new RestClientIo(opts);
    }

    private other() {
        RestClient rc(self.buildRestOptions());
    }
}
'''
        errors = self.run_check(helper % "")
        self.assertEqual(3, len(errors), errors)
        self.assertEqual(3, sum("qlib/T.qm:" in e and "TLS client options" in e for e in errors), errors)
        # the helper that adds the TLS client options passes
        self.assertEqual([], self.run_check(helper % "opts += HttpClientIo::http_client_tls_client_options("
            "config.options.restclient_options);"))
        # a helper that returns the caller's options passes
        code = '''
class C {
    private hash<auto> getOpts() {
        return opts + {"url": url};
    }
    m() {
        RestClient rc(getOpts());
    }
}
'''
        self.assertEqual([], self.run_check(code))
        # a helper with a selection in one of its returns drops the options on that path; a function that the
        # source does not define, or one that returns a hashdecl that is not of options, is not followed
        code = '''
class C {
    private hash<auto> getOpts(bool b) {
        if (b) {
            return {"url": url};
        }
        return opts;
    }
    private hash<Credentials> getCreds() {
        return {"cert": cert};
    }
    m() {
        RestClient rc(getOpts(True));
        RestClient rc2(getModuleOptions());
        RestClient rc3({"url": url} + opts, getCreds());
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        self.assertEqual([], self.run_check(code.replace("RestClient rc(getOpts(True));", "")))
        # a helper of another class of the same name does not hide the class's own: only the helper of the site's
        # class counts
        code = '''
class A {
    private hash<auto> buildRestOptions() {
        return {"url": url} + http_client_tls_client_options(opts);
    }
    m() {
        RestClient rc(buildRestOptions());
    }
}

class B {
    private hash<auto> buildRestOptions() {
        return {"url": url};
    }
    m() {
        RestClient rc(buildRestOptions());
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # nor does a function of the name that returns a hashdecl that is not of options
        code = '''
class C {
    private hash<Credentials> getOpts(bool b) {
        return {"cert": cert};
    }
    private hash<auto> getOpts() {
        return {"url": url};
    }
    m() {
        RestClient rc(getOpts());
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # a helper of a helper is followed
        code = '''
class C {
    private hash<auto> inner() {
        return {"url": url};
    }
    private hash<auto> outer() {
        return inner();
    }
    m() {
        RestClient rc(outer());
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # a static helper called by its class (also with a namespace) is followed when the file defines the class
        code = '''
class Opts {
    static hash<auto> get(string url) {
        return {"url": url};
    }
}

class C {
    m() {
        RestClient rc(Opts::get(url));
        RestClient rc2(Ns::Opts::get(url));
        RestClient rc3(Other::get(url));
    }
}
'''
        self.assertEqual(2, len(self.run_check(code)))
        self.assertEqual([], self.run_check(code.replace('return {"url": url};',
            'return {"url": url} + http_client_tls_client_options(opts);')))
        # the forms of AgUiConnection::makeManagerOptions() and HttpConnection::getAsyncConnectionManager(): a typed
        # hash built in a static helper, and a typed literal in the site's function, with the TLS options added
        # (qore#9124 review: without the addition, each drops them)
        code = '''
class AgUiConnection {
    constructor(*hash<auto> opts) {
        mgr = new HttpClientIo::HttpClientConnectionManager(makeManagerOptions(opts));
    }
    private static hash<HttpClientIo::HttpClientConnectionManagerOptions> makeManagerOptions(
            *hash<auto> opts) {
        hash<HttpClientIo::HttpClientConnectionManagerOptions> rv();
        foreach hash<auto> i in ((opts ?? {}).pairIterator()) {
            if (rv.hasKey(i.key)) {
                rv{i.key} = i.value;
            }
        }
        rv += ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(opts);
        return rv;
    }
}

class HttpConnection {
    static HttpClientIo::HttpClientConnectionManager getAsyncConnectionManager(*hash<auto> opts) {
        hash<HttpClientIo::HttpClientConnectionManagerOptions> async_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
                "protocol": opts.protocol,
            };
        async_opts += HttpConnection::getAsyncTlsManagerOptions(opts);
        HttpClientIo::HttpClientConnectionManager rv(async_opts);
        return rv;
    }
}
'''
        self.assertEqual([], self.run_check(code))
        self.assertEqual(1, len(self.run_check(code.replace(
            "        rv += ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(opts);\n", ""))))
        self.assertEqual(1, len(self.run_check(code.replace(
            "        async_opts += HttpConnection::getAsyncTlsManagerOptions(opts);\n", ""))))

    def test_wrapped_function_header(self):
        # a site in a function whose header is wrapped is checked against that function (qore#9124:
        # Voyage's getSharedClient() was taken for the function before it)
        code = '''
class C {
    static hash<auto> before(string a) {
        return {"a": a};
    }

    static RestClientIo getShared(*string url, string api_key, *timeout req_timeout,
            *timeout connect_timeout) {
        hash<auto!> opts = {"apikey": api_key};
        if (url) {
            opts.url = url;
        }
        RestClientIo client(opts);
        return client;
    }
}
'''
        errors = self.run_check(code)
        self.assertEqual(1, len(errors), errors)
        # the site is the function's: the known list names it
        self.assertEqual([], self.run_check(code, ["qlib/T.qm:getShared"]))
        # also for a constructor whose base class initialization is on a line of its own (qore#9124 review:
        # DebugMcpRemoteSession's constructor was taken for its base class)
        code = '''
class C inherits B {
    constructor(string url, *string token)
            : B(token) {
        WebSocketClient wsc(\\wscEvent(), {"url": url});
    }
}
'''
        self.assertEqual([], self.run_check(code, ["qlib/T.qm:constructor"]))

    def test_later_assignment_adds_options(self):
        # options declared as a selection and then assigned with the caller's TLS options pass
        code = '''
sub f(string endpoint, *hash<auto> tls) {
    hash<auto!> rest_opts = {"url": endpoint, "max_redirects": 0};
    if (tls) {
        rest_opts = RestClient::rest_service_tls_options(rest_opts + tls);
    }
    RestClientIo rest(rest_opts);
}
'''
        self.assertEqual([], self.run_check(code))
        # a later assignment of another selection does not
        self.assertEqual(1, len(self.run_check(code.replace("rest_service_tls_options(rest_opts + tls)",
            "rest_service_tls_options({\"url\": endpoint})"))))
        # nor does an assignment after the site
        code = '''
sub f(string endpoint, *hash<auto> tls) {
    hash<auto> o = {"url": endpoint};
    RestClientIo rest(o);
    o = tls;
}
'''
        self.assertEqual(1, len(self.run_check(code)))

    def test_helper_call_passes(self):
        code = '''
class C {
    constructor(string url, *hash<auto> opts) {
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        RestClient rc({"url": url} - "x");
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
            "connect_timeout": opts.connect_timeout,
        };
        mgr_opts += ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(opts);
        mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }
}
'''
        self.assertEqual([], self.run_check(code))

    def test_helper_must_reach_site(self):
        # a helper whose result does not reach the site's options does not pass it
        code = '''
class C {
    constructor(string url, *hash<auto> opts) {
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        RestClient rc({"url": url, "timeout": opts.timeout});
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # nor does one whose result reaches another site of the function
        code = '''
class C {
    constructor(string url, *hash<auto> opts) {
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        RestClient rc1({"url": url} + tls);
        RestClient rc2({"url": url, "timeout": opts.timeout});
    }
}
'''
        self.assertEqual(1, len(self.run_check(code)))
        # nor one whose options pick a key of a helper's result, inline or through a variable
        for site in ('RestClient rc({"url": url, "ssl_verify_cert": tls.ssl_verify_cert});',
                'hash<auto> o = {"url": url, "ssl_verify_cert": tls.ssl_verify_cert};\n        RestClient rc(o);'):
            code = '''
class C {
    constructor(string url, *hash<auto> opts) {
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        %s
    }
}
''' % site
            self.assertEqual(1, len(self.run_check(code)), site)

    def test_other_selections_fail(self):
        for code in (
                # the h.(...) slice
                'class C {\n    m(*hash<auto> opts) {\n        RestClient rc(opts.("url", "timeout"));\n    }\n}\n',
                'class C {\n    m(*hash<auto> opts) {\n        RestClient rc(opts.(Keys));\n    }\n}\n',
                # an untyped declaration
                'class C {\n    m(*hash<auto> opts) {\n        hash o;\n        o.url = opts.url;\n'
                '        RestClient rc(o);\n    }\n}\n',
                # a hash declared without an initializer and filled in key by key
                'class C {\n    m(*hash<auto> opts) {\n        hash<auto> o;\n        o.url = opts.url;\n'
                '        RestClient rc(o);\n    }\n}\n',
                # a client created with a key of the caller's options only
                'class C {\n    m(*hash<auto> opts) {\n        RestClient rc(opts.url);\n    }\n}\n'):
            self.assertEqual(1, len(self.run_check(code)), code)
        # a declared hash that the caller's options are added to passes them
        code = ('class C {\n    m(*hash<auto> opts) {\n        hash<auto> o;\n        o += opts;\n'
            '        RestClient rc(o);\n    }\n}\n')
        self.assertEqual([], self.run_check(code))

    def test_known_list_per_site(self):
        code = ('class C {\n    m(*hash<auto> opts) {\n        RestClient rc1({"url": opts.url});\n'
            '        RestClient rc2({"url": opts.url});\n    }\n}\n')
        # two sites need two entries: a second site of a listed function fails (both sites of the function are named)
        self.assertEqual(2, len(self.run_check(code, ("qlib/T.qm:m",))))
        self.assertEqual([], self.run_check(code, ("qlib/T.qm:m", "qlib/T.qm:m")))
        # one fixed site of two leaves an entry too many
        errors = self.run_check(code.replace('rc2({"url": opts.url})', "rc2(opts)"), ("qlib/T.qm:m", "qlib/T.qm:m"))
        self.assertEqual(1, len(errors), errors)
        self.assertIn("no longer fails", errors[0])

    def test_annotated_site_passes(self):
        code = '''
class C {
    m() {
        # tls-options: none - the internal service on the loopback address takes no options of a caller
        HTTPClient hc({"url": "http://127.0.0.1:8001"});
    }
}
'''
        self.assertEqual([], self.run_check(code))
        # a malformed exemption is an error, and exempts nothing
        errors = self.run_check(code.replace("# tls-options: none - the", "# tls-options: none"))
        self.assertEqual(2, len(errors), errors)

    def test_known_list(self):
        code = "class C {\n    m(*hash<auto> opts) {\n        RestClient rc({\"url\": opts.url});\n    }\n}\n"
        # a known site passes
        self.assertEqual([], self.run_check(code, ("qlib/T.qm:m",)))
        # the list may only shrink: an entry that no longer fails is an error
        errors = self.run_check(code.replace('{"url": opts.url}', "opts"), ("qlib/T.qm:m",))
        self.assertEqual(1, len(errors), errors)
        self.assertIn("no longer fails", errors[0])

    def test_login_url_rule(self):
        # a URL of a login response set with setURL() in a hook, or in a method of the class that a hook calls
        code = '''
class C inherits RestClient {
    private setOAuth2LoginInfo(hash<auto> h) {
        RestClient::setOAuth2LoginInfo(h);
        instance_url = h.instance_url;
        setApi();
    }

    private setApi() {
        setURL(instance_url);
    }

    private *hash<auto> getUpdateOptionsAfterLogin(hash<auto> h) {
        self.setURL(h.url);
    }
}
'''
        errors = self.run_check(code)
        self.assertEqual(2, len(errors), errors)
        self.assertTrue(all("login-response hook" in e for e in errors), errors)
        # setServerGivenURL() passes
        self.assertEqual([], self.run_check(code.replace("setURL(", "setServerGivenURL(")))
        # copyWithUrl() of a hook, and setURL() of another object (a polling operation's client)
        code2 = '''
class P inherits RestPingPollOperation {
    private gotOAuth2LoginInfo(hash<auto> h) {
        rc.gotOAuth2LoginInfo(h, True);
        rc.setURL(h.instance_url);
    }
}

class D inherits RestClientIo {
    private *hash<auto> getUpdateOptionsAfterLogin(hash<auto> h) {
        api = copyWithUrl(h.instance_url);
    }
}
'''
        errors = self.run_check(code2)
        self.assertEqual(2, len(errors), errors)
        # a method that no hook calls is not checked
        code3 = '''
class C inherits RestClient {
    setBase(string url) {
        setURL(url);
    }

    private loginIntern(*reference<hash> info) {
        on_success setURL(getURL() + "/x");
        return RestClient::loginIntern(\\info);
    }
}
'''
        errors = self.run_check(code3)
        self.assertEqual(1, len(errors), errors)
        self.assertIn("qlib/T.qm:8:", errors[0])
        # an exemption of a URL of the configured origin, which must be well-formed
        exempt = code3.replace("        on_success", "        # login-url: configured origin - a path of the "
            "client's own URL\n        on_success")
        self.assertEqual([], self.run_check(exempt))
        errors = self.run_check(exempt.replace("configured origin - a path", "a path"))
        self.assertEqual(2, len(errors), errors)
        self.assertIn("malformed exemption", "\n".join(errors))
        # the exemption is on the line directly above the call
        errors = self.run_check(exempt.replace("own URL\n        on_success", "own URL\n\n        on_success"))
        self.assertEqual(1, len(errors), errors)
        self.assertIn("qlib/T.qm:10:", errors[0])
        # the methods that point a client at a URL of a login response outside the hooks are checked as the hooks are,
        # with the methods that they call
        code4 = '''
class S inherits RestClientIo {
    S getApiClient() {
        return copyWithUrl(instance_url + "/v1");
    }

    useInstanceUrl() {
        setInstance();
    }

    private setInstance() {
        setURL(instance_url);
    }
}
'''
        errors = self.run_check(code4)
        self.assertEqual(2, len(errors), errors)
        self.assertEqual([], self.run_check(code4.replace("copyWithUrl(", "copyForOtherOrigin(")
            .replace("setURL(", "setServerGivenURL(")))

    def test_login_url_rule_qlib_mutant(self):
        # the polling ping operation of Salesforce pointed its client at the instance with setURL() (qore#9124)
        sources, raw = qlib_sources()
        path = "qlib/SalesforceRestClient.qm"
        self.assertIn("src.useInstanceUrl();", raw[path])
        raw[path] = raw[path].replace("src.useInstanceUrl();", "src.setURL(h.instance_url);")
        sources[path] = strip_comments(raw[path])
        errors = evaluate(sources, raw, read_known())
        self.assertEqual(1, len(errors), errors)
        self.assertIn("SalesforceRestClient.qm", errors[0])

    def test_login_value_roots_qlib_mutants(self):
        # the API client of SalesforceRestClientIo and useInstanceUrl() of SalesforceRestClient point a client at the
        # instance URL of the login response outside the hooks (qore#9124)
        path = "qlib/SalesforceRestClient.qm"
        for old, new in (
                ("cast<SalesforceRestClientIo>(copyForOtherOrigin(base + path))",
                 "cast<SalesforceRestClientIo>(copyWithUrl(base + path))"),
                ("""                "performed first";
        }
        setServerGivenURL(instance_url);""", """                "performed first";
        }
        setURL(instance_url);"""),
            ):
            sources, raw = qlib_sources()
            self.assertEqual(1, raw[path].count(old), old)
            raw[path] = raw[path].replace(old, new)
            sources[path] = strip_comments(raw[path])
            errors = evaluate(sources, raw, read_known())
            self.assertEqual(1, len(errors), errors)
            self.assertIn("SalesforceRestClient.qm", errors[0])

    def test_comments_ignored(self):
        code = '''
class C {
    m(*hash<auto> opts) {
        # RestClient rc({"url": opts.url});
        /* RestClient rc({"url": opts.url}); */
        RestClient rc(opts);
    }
}
'''
        self.assertEqual([], self.run_check(code))


if __name__ == "__main__":
    unittest.main()
