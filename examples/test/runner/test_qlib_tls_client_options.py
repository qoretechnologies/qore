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
one line per site, so a function with two sites has two lines.  The list may only shrink: an entry that no longer
fails is an error, so that it is removed when its site is fixed, a new site of a listed function fails, and the number
of entries is pinned (``KNOWN_SIZE``).

The check reads the source text: options passed through a helper of another function, or built in a way that it does
not recognize, are not seen, so a module author keeps to the rule in those as well.  Known limits: a selection to
which any hash other than a literal or a slice is added (a local variable, the result of a call) counts as passing
the caller's options through; a selection is followed back one assignment only (``a = {...}; b = a;`` passes), and
only the first assignment of a variable decides; a list of keys in a variable (``opts{keys}``, ``opts.(keys)``) is
not seen as a slice; a single key of the caller's options is seen only as ``x.url`` or ``x.<name>_url`` (not
``x{"url"}`` nor a local variable that holds it), and ``self.url`` counts as one.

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
KNOWN_SIZE = 50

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


def enclosing_function(lines, index):
    """Returns the index of the header line of the function around the line at index, and its name"""
    for i in range(index, -1, -1):
        line = lines[i]
        if CONTROL.match(line):
            continue
        m = FUNC_HEADER.match(line)
        if m:
            return i, m.group("name")
    return 0, "<top>"


#: a hash literal or a hashdecl literal
LITERAL = re.compile(r"^(?:<[\w:]+>\s*)?\{.*\}$|^hash<[\w:]+>\s*\(\s*\{.*\}\s*\)$", re.S)
#: a slice of a hash by a list of keys: a list, a constant or more than one string, as h{...} or h.(...)
SLICE = re.compile(r"^[\w.()]+\s*\{\s*(?:\(|(?:\w+::)*[A-Z]\w*\s*\}|\"[^\"]*\"\s*,)"
    r"|^\w+(?:\.\w+)*\s*\.\s*\(\s*(?:(?:\w+::)*[A-Z]\w*\s*\)|\"[^\"]*\"\s*,)", re.S)
#: the URL of the caller's options as the only argument of the construction, as new A2aClient(options.url): a client
#: created with no options
ONE_KEY = re.compile(r"^[a-z_]\w*\.(?:url|\w*_url)$")
#: functions whose result is the options that they are given, with others added
WRAPPERS = re.compile(r"^(?:\w+::)*(?:rest_service_tls_options|cast<[^>]*>)\s*\(", re.S)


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


def is_selection(expr):
    """Returns True if the expression is a selection of options: literals and slices only, which a hash of the
    caller added to it (a + b) is not"""
    expr = expr.strip()
    if not expr:
        return False
    m = WRAPPERS.match(expr)
    if m and expr.endswith(")"):
        return is_selection(balanced(expr, m.end() - 1))
    terms = split_terms(expr)
    return all(SLICE.match(t) or LITERAL.match(t) for t in terms)


def declared_selection(func_text, var):
    """Returns True if the variable is a selection in the function text: declared or assigned as one, or declared
    empty and filled in key by key"""
    v = re.escape(var)
    # options of the caller added to it pass them through: var += expr;
    for m in re.finditer(r"(?:^|[\s;(])" + v + r"\s*\+=\s*", func_text):
        end = func_text.find(";", m.end())
        if not is_selection(func_text[m.end():end if end >= 0 else None]):
            return False
    # T var = expr; var = expr;
    for m in re.finditer(r"(?:^|[\s;(])" + v + r"\s*=\s*(?!=)", func_text):
        end = func_text.find(";", m.end())
        expr = func_text[m.end():end if end >= 0 else None]
        if is_selection(expr):
            return True
        return False
    # T var(expr); T var();
    m = re.search(r"\bhash<[\w:]+>\s+" + v + r"\s*\(", func_text)
    if m:
        args = balanced(func_text, m.end() - 1).strip()
        return not args or is_selection(args)
    # T var; (filled in key by key)
    if re.search(r"(?:\*?\bhash(?:<[\w:]+>)?|\bauto)\s+" + v + r"\s*;", func_text):
        return True
    return False


def selection_args(call_args, func_text):
    """Returns True if an argument of the call is a selection of options, or if the only argument is a key of the
    caller's options (a client created with no options)"""
    args = split_args(call_args)
    if len(args) == 1 and ONE_KEY.match(args[0]):
        return True
    for arg in args:
        if is_selection(arg):
            return True
        if re.match(r"^[a-z_]\w*$", arg) and declared_selection(func_text, arg):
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
            start, name = enclosing_function(lines, index)
            func_text = "\n".join(lines[start:])
            body_start = text.find("{", sum(len(x) + 1 for x in lines[:start]))
            if body_start >= 0:
                func_text = balanced(text, body_start)
            if not selection_args(args, func_text):
                continue
            if any(MARKER.match(raw_lines[i]) for i in range(max(0, index - MARKER_RANGE), index + 1)):
                continue
            failing.append(("%s:%s" % (path, name), "%s:%d" % (path, index + 1)))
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
                'RestClient rc(opts{KeyList});'):
            code = "class C {\n    constructor(*hash<auto> opts) {\n        %s\n    }\n}\n" % site
            self.assertEqual(1, len(self.run_check(code)), site)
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
