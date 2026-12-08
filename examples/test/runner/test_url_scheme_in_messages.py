#!/usr/bin/env python3
"""The protocol of a parsed URL is given in a message of a user module only through get_masked_url_scheme() (#8912).

parse_url() returns the text before the first "://" of a URL as its protocol, so for a string without a scheme that
has a "://" later (in its path or its query) the protocol can hold the user information of the URL and so its
password.  A module that gives the protocol in an exception (its message or its argument), an error or a log line
gives it through get_masked_url_scheme(), which returns it only if it is a valid scheme (the check of the builtin
clients).

This test scans the user modules in qlib/ statement by statement and follows the parsed URLs of each block:
- a parsed URL is a hash assigned from parse_url() (also Qore::parse_url()) or from a parseUrl() method, a
  hash<UrlInfo> variable or parameter, the urlh member of a connection, a copy of one, or a hash that one is merged
  into (+=, +); in a file that merges a parsed URL into another hash, the protocol of any hash is taken for that of a
  parsed URL, as the hash can reach another method (such as a constructor that takes it as its options);
- a tainted value is a protocol copied into a variable, or a string or hash built from one (by concatenation,
  sprintf(), a hash literal, or a "??" default, which gives the protocol whenever there is one);
- a parsed URL is also one assigned from a branch of a conditional expression (c ? parse_url(u) : NOTHING), and the
  variable of a foreach over a list that a parse_url() call builds (foreach hash h in (map parse_url($1), urls));
- the protocol is also the quoted key uh."protocol";
- a tainted value is also a member of a hash or an object assigned a tainted value (e.desc = sprintf(.., uh.protocol)),
  which a later message gives;
and reports a message statement (throw, rethrow, raiseError(), a log call, print() or printf()) that gives a protocol
of a parsed URL or a tainted value as a value (an argument, an operand of '+' or '??', a value of a hash) that get_masked_url_scheme() does
not wrap.  A protocol that a module checked against a fixed list of schemes before it gives it can be listed in
ALLOWED with the reason.

The scan works on the text of one file and cannot follow: a scheme stored in a member and given in another method; a
parsed URL stored in a member hash (other than urlh); a helper method or function that returns
parse_url(x).protocol; a slice of a parsed URL such as uh{"protocol", "host"}; and a parsed URL merged into a hash in
one file of a module and given in another file of it.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a statement that gives text to a message: an exception, an error or a log line (a formatted string assigned to a
# variable is followed as a tainted value)
# (the logging helpers of the modules too, such as logArgs(), logIntern(), logErrorToListener(), logDiagnostic(); not
# sprintf() alone, which builds URLs more often than messages)
MESSAGE = re.compile(r"\b(?:throw|rethrow)\b|\b(?:\w*[Ll]og\w*|\w*[Ee]rror\w*|\w*[Ww]arn\w*|raise\w*|printf|print|info|"
                     r"debug|trace|fatal|detail\w*)\s*\(")
# a call that returns a parsed URL
PARSE_CALL = r"(?:\bQore\s*::\s*)?\bparse_url\s*\(|(?:\b\w+\s*(?:::|\.)\s*)?\bparseUrl\s*\("
# a call that returns a parsed URL, then the field taken from it, if any
PARSE_CALL_FIELD = re.compile(r"(?:%s)[^;]*?\)\s*(?:\.\s*\"?(\w+)\"?|\{\s*\"(\w+)\"\s*\})?\s*$" % PARSE_CALL)
# the protocol key of a hash: .protocol, ."protocol" or {"protocol"}
PROTOCOL_KEY = r"(?:\.\s*protocol\b|\.\s*\"protocol\"|\{\s*\"protocol\"\s*\})"
# a parse_url() call in a branch of a conditional expression: after '?' or after the ':' of the else branch (not
# "::"), with arguments that can hold one level of parentheses, and followed by the ':' or the end of the value
TERNARY_PARSE = re.compile(r"(?:\?|(?<!:):(?!:))\s*((?:%s)[^()]*(?:\([^()]*\)[^()]*)*\))\s*(?=:(?!:)|;|$)" % PARSE_CALL)
# a foreach statement: the name of its variable and its list
FOREACH = re.compile(r"\bforeach\s+(?:[\w:*]+(?:\s*<[^>]*>)?\s+)?(\w+)\s+in\s*\((.*)\)\s*\{$")
# an assignment to a member of a hash or an object (e.desc = ...): the member is followed as a tainted value
MEMBER_ASSIGN = re.compile(r"(?<![\w.$])(\w+\s*\.\s*\w+)\s*=(?!=)")
# a hash<UrlInfo> declaration or parameter
URLINFO_DECL = re.compile(r"\bhash\s*<\s*(?:Qore\s*::\s*)?UrlInfo\s*>\s+(\w+)")
# a declaration of a variable (with or without a value): a type and a name followed by ';' or '='
DECL = re.compile(r"(?<![\w.$])(\*?[A-Za-z_][\w:]*(?:\s*<[^;=()]*>)?)\s+(\w+)\s*(?=;|=(?!=))")
# words that precede a name in a statement that is not a declaration
KEYWORDS = {"return", "throw", "rethrow", "delete", "remove", "new", "case", "else", "my", "our", "in"}
# an assignment: a declaration with a value, "=" or "+=" (not "==", "<=", ...), to a variable (not to a member of a
# hash or an object, whose name is the hash or object)
ASSIGN = re.compile(r"(?<![\w.$])(\w+)\s*(\+=|=)(?!=)")
# the member of AbstractConnection with the parsed URL of a connection (from parseUrl(), which calls parse_url() for
# the connections that do not parse their URL in another way); it is a parsed URL in every file
MEMBERS = ("urlh",)
# what can precede a value: '(' or ',' (an argument), '+' (concatenation), ':' (a hash value or the else branch), '?'
# (the then branch), '=' (an assignment), "return", "??"
BEFORE_VALUE = r"(?:[(,+:?=]|\breturn|\?\?)\s*"
# what can follow a value, after an optional case conversion or string conversion: ',' or ')' (an argument), '+',
# ';', '}', ':' (the then branch) or "??" (a default, which gives the value whenever there is one)
AFTER_VALUE = r"\s*(?:\.\s*(?:lwr|upr|toString|trim)\s*\(\s*\)\s*)*(?=[,)+;}:]|\?\?)"

# (file relative to qlib/, line): the reason the protocol in that message cannot hold user information
ALLOWED = {
}


def code_lines(text):
    """The code of each line, without comments and with the text of string literals removed ("protocol" is kept, as
    a hash key), so that neither a comment nor a format string can match.  A '#' outside a string starts a comment
    to the end of the line; a block comment ends with "*/".  A string does not continue past the end of a line here,
    so that a quote in a regular expression cannot hide the lines after it."""
    out = []
    in_block = False
    for line in text.splitlines():
        code = []
        i = 0
        n = len(line)
        while i < n:
            if in_block:
                end = line.find("*/", i)
                if end < 0:
                    i = n
                    break
                in_block = False
                i = end + 2
                continue
            c = line[i]
            if c == "#":
                break
            if c == "/" and line.startswith("/*", i):
                in_block = True
                i += 2
                continue
            if c in "\"'":
                j = i + 1
                while j < n and line[j] != c:
                    j += 2 if line[j] == "\\" else 1
                literal = line[i + 1:j]
                code.append('"protocol"' if literal == "protocol" else '""')
                i = j + 1
                continue
            code.append(c)
            i += 1
        out.append("".join(code))
    return out


def statements(lines):
    """Yields (line number, statement code, block depth at its start) for each statement: the code lines up to a
    ';', '{' or '}'."""
    start = None
    buf = []
    depth = 0
    start_depth = 0
    for n, line in enumerate(lines, 1):
        code = line.strip()
        if not code:
            continue
        if start is None:
            start = n
            start_depth = depth
        buf.append(code)
        depth += code.count("{") - code.count("}")
        if code.endswith((";", "{", "}")):
            yield start, " ".join(buf), start_depth
            start = None
            buf = []
    if buf:
        yield start, " ".join(buf), start_depth


class Scope:
    """The parsed URLs and tainted values known in the blocks of a file: (name, depth of its block) pairs"""

    def __init__(self):
        self.parsed = {name: 0 for name in MEMBERS}
        self.tainted = {}
        # the variables declared in the blocks: an assignment in an inner block (such as a try block) to a variable
        # declared outside it sets it for the block of the declaration
        self.declared = {}

    def set(self, names, name, depth):
        """Records a name for the block of its declaration, if it is declared in an enclosing block"""
        depth = min(depth, self.declared.get(name, depth), names.get(name, depth))
        names[name] = depth

    def leave(self, depth):
        """Forgets the names of the blocks deeper than depth"""
        for names in (self.parsed, self.tainted, self.declared):
            for name in [k for k, d in names.items() if d > depth]:
                del names[name]


def value_exprs(scope, merged):
    """The regular expressions of the protocol of a parsed URL and of a tainted value"""
    exprs = [r"(?:%s)[^;]*?\)\s*%s" % (PARSE_CALL, PROTOCOL_KEY)]
    if merged:
        exprs.append(r"\b\w+\s*%s" % PROTOCOL_KEY)
    else:
        for name in sorted(scope.parsed):
            exprs.append(r"\b%s\s*%s" % (re.escape(name), PROTOCOL_KEY))
    for name in sorted(scope.tainted):
        # a member (e.desc) is matched with any spaces around its '.'
        exprs.append(r"(?<![\w.$])%s\b(?!\s*[.({\[])" % r"\s*\.\s*".join(re.escape(p) for p in name.split(".")))
    return exprs


def raw_values(stmt, exprs):
    """The values in the statement that give a protocol and that get_masked_url_scheme() does not wrap"""
    found = []
    for expr in exprs:
        for m in re.finditer(r"(?:%s)(%s)%s" % (BEFORE_VALUE, expr, AFTER_VALUE), stmt):
            if re.search(r"get_masked_url_scheme\s*\(\s*$", stmt[:m.start(1)]):
                continue
            found.append((m.start(1), m.group(1)))
    return [v for _, v in sorted(set(found))]


def offenders_in(rel, text):
    lines = code_lines(text)
    stmts = list(statements(lines))
    # a file that merges a parsed URL into another hash: found in a first pass, as the merge can come after the
    # method that gives the protocol
    merged = False
    scope = Scope()
    for n, stmt, depth in stmts:
        scope.leave(depth)
        merged = track(stmt, depth, scope) or merged
    scope = Scope()
    found = []
    for n, stmt, depth in stmts:
        scope.leave(depth)
        if MESSAGE.search(stmt) and (rel, n) not in ALLOWED:
            for value in raw_values(stmt, value_exprs(scope, merged)):
                found.append("%s:%d: %s" % (rel, n, re.sub(r"\s+", "", value)))
        track(stmt, depth, scope)
    return found


def track(stmt, depth, scope):
    """Records the parsed URLs and tainted values that the statement creates; returns True if it merges a parsed URL
    into another hash"""
    merged = False
    # a block that the statement opens holds its parameters
    inner = depth + stmt.count("{") - stmt.count("}") if stmt.endswith("{") else depth
    for m in DECL.finditer(stmt):
        if m.group(1) not in KEYWORDS:
            scope.declared.setdefault(m.group(2), depth)
    m = FOREACH.search(stmt)
    if m and re.search(PARSE_CALL, m.group(2)):
        # the variable of a foreach over parsed URLs holds one in the loop's block
        scope.parsed[m.group(1)] = inner
    for m in MEMBER_ASSIGN.finditer(stmt):
        rhs = stmt[m.end():]
        if ";" in rhs:
            rhs = rhs[:rhs.index(";") + 1]
        if raw_values("=" + rhs, value_exprs(scope, False)):
            scope.set(scope.tainted, re.sub(r"\s+", "", m.group(1)), depth)
    for m in URLINFO_DECL.finditer(stmt):
        scope.parsed[m.group(1)] = inner if re.search(r"\(\s*[^;]*$", stmt[:m.start()]) and stmt.endswith("{") \
            else depth
    for m in ASSIGN.finditer(stmt):
        name, op = m.group(1), m.group(2)
        # the value of the assignment, with the ';' that ends it
        rhs = stmt[m.end():]
        if ";" in rhs:
            rhs = rhs[:rhs.index(";") + 1]
        tm = TERNARY_PARSE.search(rhs.rstrip(" ;"))
        if tm and not re.match(r"\s*(?:%s)" % PARSE_CALL, rhs):
            # a parsed URL from a branch of a conditional expression
            pc = PARSE_CALL_FIELD.search(tm.group(1))
            field = (pc.group(1) or pc.group(2)) if pc else None
            if field == "protocol":
                scope.set(scope.tainted, name, depth)
            elif not field:
                scope.set(scope.parsed, name, depth)
            continue
        if re.match(r"\s*(?:%s)" % PARSE_CALL, rhs):
            pc = PARSE_CALL_FIELD.search(rhs.rstrip(" ;"))
            field = (pc.group(1) or pc.group(2)) if pc else None
            if field == "protocol":
                scope.set(scope.tainted, name, depth)
            elif not field:
                # the parsed URL itself, also when it is merged into the variable or with another hash
                if op == "+=" or not pc:
                    merged = True
                scope.set(scope.parsed, name, depth)
            continue
        # the operands of the value itself, not the arguments of a call in it: a parsed URL given to a call is not
        # copied or merged
        top = rhs
        while True:
            inner_removed = re.sub(r"\([^()]*\)|\[[^\[\]]*\]|\{[^{}]*\}", "_", top)
            if inner_removed == top:
                break
            top = inner_removed
        operands = re.findall(r"(?<![\w.$])(\w+)\b(?!\s*[.({\[])", top)
        parsed_operands = [o for o in operands if o in scope.parsed and o != name]
        if parsed_operands and not re.search(r"\b(?:get_masked_url|get_safe_url)\s*\(", rhs):
            if op == "+=" or re.search(r"\+", rhs) or name in scope.parsed:
                merged = True
            scope.set(scope.parsed, name, depth)
            continue
        if raw_values("=" + rhs, value_exprs(scope, False)):
            scope.set(scope.tainted, name, depth)
    return merged


class UrlSchemeInMessagesTest(unittest.TestCase):
    def check(self, src, expected):
        self.assertEqual(expected, offenders_in("t.qm", src), src)

    def test_direct_arguments(self):
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("scheme %y unknown", uh.protocol);\n'
            'raiseError("scheme %y in %y", uh.protocol.lwr(),\n'
            '    get_masked_url(url));\n'
            'log(LoggerLevel::INFO, "%s", parse_url(url).protocol);\n'
            'throw "X", sprintf("%y", uh{"protocol"});\n'
            'throw "X", sprintf("%y", uh{"host"});\n'
            'error("%y", uh.protocol); /* a comment\n'
            ' that ends here */\n',
            ["t.qm:2: uh.protocol", "t.qm:3: uh.protocol", "t.qm:5: parse_url(url).protocol",
             't.qm:6: uh{"protocol"}', "t.qm:8: uh.protocol"])

    def test_wrapped_and_not_values(self):
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("scheme %y unknown", get_masked_url_scheme(uh.protocol));\n'
            'throw "X", sprintf("%y", get_masked_url_scheme(uh.protocol) ?? "");\n'
            'if (uh.protocol == "http") { x(); }\n'
            'string u = sprintf("%s://%s", uh.protocol ?? "https", uh.host);\n'
            'string mime = "*/*"; if (x =~ /"/) { y(); }\n'
            '# throw "X", sprintf("%y", uh.protocol);\n'
            'throw "X", sprintf("uh.protocol %y", get_masked_url(url));\n'
            '/** @code{.py}\n'
            'throw "X", sprintf("%y", uh.protocol);\n'
            '    @endcode\n'
            '*/\n'
            '*hash ph = Protocols{uh.protocol};\n'
            'throw "X", sprintf("%y", ph.port);\n'
            'bool ssl = uh.protocol == "https";\n'
            'throw "X", sprintf("%y", ssl);\n',
            [])

    def test_logging_helpers(self):
        """The logging helpers of the modules give messages too"""
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'logArgs(LoggerLevel::INFO, "scheme %y", uh.protocol);\n'
            'logIntern("scheme %y", uh.protocol);\n'
            'logErrorToListener("scheme %y", uh.protocol);\n'
            'logDiagnostic(sprintf("scheme %y", uh.protocol));\n'
            'logArgs(LoggerLevel::INFO, "scheme %y", get_masked_url_scheme(uh.protocol));\n',
            ["t.qm:2: uh.protocol", "t.qm:3: uh.protocol", "t.qm:4: uh.protocol", "t.qm:5: uh.protocol"])

    def test_members(self):
        self.check('throw "X", sprintf("%y %y", name, urlh.protocol);\n'
                   'throw "X", sprintf("%y", get_masked_url_scheme(urlh.protocol));\n',
                   ["t.qm:1: urlh.protocol"])

    def test_qore_namespace_and_parse_url_method(self):
        self.check(
            'hash<auto> a = Qore::parse_url(url);\n'
            'throw "X", sprintf("%y", a.protocol);\n'
            'hash<auto> b = parseUrl(url);\n'
            'throw "X", sprintf("%y", b.protocol);\n'
            'hash<auto> c = AbstractConnection::parseUrl(url);\n'
            'throw "X", sprintf("%y", c.protocol);\n'
            'hash<auto> d = self.parseUrl(url);\n'
            'throw "X", sprintf("%y", d.protocol);\n',
            ["t.qm:2: a.protocol", "t.qm:4: b.protocol", "t.qm:6: c.protocol", "t.qm:8: d.protocol"])

    def test_urlinfo_declarations_and_parameters(self):
        self.check(
            'private check(hash<UrlInfo> info) {\n'
            '    throw "X", sprintf("%y", info.protocol);\n'
            '}\n'
            'other() {\n'
            '    throw "X", sprintf("%y", info.protocol);\n'
            '    hash<UrlInfo> h;\n'
            '    throw "X", sprintf("%y", h.protocol);\n'
            '}\n',
            ["t.qm:2: info.protocol", "t.qm:7: h.protocol"])

    def test_concatenation(self):
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", "scheme " + uh.protocol + " unknown";\n'
            'throw "X", "scheme " + uh.protocol;\n',
            ["t.qm:2: uh.protocol", "t.qm:3: uh.protocol"])

    def test_copied_into_a_local(self):
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'string p = uh.protocol;\n'
            'throw "X", sprintf("%y", p);\n'
            'string q = parse_url(url).protocol;\n'
            'throw "X", sprintf("%y", q);\n'
            'string s = get_masked_url_scheme(uh.protocol);\n'
            'throw "X", sprintf("%y", s);\n'
            'string h = parse_url(url).host;\n'
            'throw "X", sprintf("%y", h);\n',
            ["t.qm:3: p", "t.qm:5: q"])

    def test_built_string(self):
        """A URL built from the protocol and given in a message, as in an on_error handler"""
        self.check(
            'on_error {\n'
            '    hash<UrlInfo> url_info = parse_url(getSafeURL());\n'
            '    string url = sprintf("%s://", url_info.protocol);\n'
            '    url += url_info.host;\n'
            '    rethrow $1.err, sprintf("%s (REST URL %y)", $1.desc, url);\n'
            '}\n'
            'throw "X", sprintf("%y", url);\n',
            ["t.qm:5: url"])

    def test_exception_arg(self):
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", "unknown scheme", {"scheme": uh.protocol};\n'
            'throw "X", "unknown scheme", {"scheme": get_masked_url_scheme(uh.protocol)};\n',
            ["t.qm:2: uh.protocol"])

    def test_merged_hash(self):
        """A parsed URL merged into options that another method gives the protocol of"""
        self.check(
            'constructor(hash<auto> conf) {\n'
            '    throw "X", sprintf("invalid URL scheme %y", conf.protocol);\n'
            '}\n'
            'factory(string url) {\n'
            '    hash<auto> copts = {};\n'
            '    hash<UrlInfo> url_info = parse_url(url);\n'
            '    copts += url_info;\n'
            '}\n',
            ["t.qm:2: conf.protocol"])
        self.check(
            'hash<UrlInfo> url_info = parse_url(url);\n'
            'hash<auto> opts = {"a": 1} + url_info;\n'
            'throw "X", sprintf("%y", opts.protocol);\n',
            ["t.qm:3: opts.protocol"])
        # merged directly from the call: the protocol of another hash of the file is given
        self.check(
            'a(hash<auto> conf) {\n'
            '    throw "X", sprintf("%y", conf.protocol);\n'
            '}\n'
            'b(string url) {\n'
            '    hash<auto> opts = {};\n'
            '    opts += parse_url(url);\n'
            '}\n',
            ["t.qm:2: conf.protocol"])
        self.check(
            'a(hash<auto> conf) {\n'
            '    throw "X", sprintf("%y", conf.protocol);\n'
            '}\n'
            'b(string url) {\n'
            '    hash<auto> opts = parse_url(url) + {"a": 1};\n'
            '}\n',
            ["t.qm:2: conf.protocol"])
        # only another key of a parsed URL: no protocol
        self.check(
            'a(hash<auto> conf) {\n'
            '    throw "X", sprintf("%y", conf.protocol);\n'
            '}\n'
            'b(string url) {\n'
            '    string h = parse_url(url).host;\n'
            '}\n',
            [])

    def test_default(self):
        """A "??" default gives the protocol whenever there is one"""
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("%y", uh.protocol ?? "http");\n',
            ["t.qm:2: uh.protocol"])

    def test_assigned_in_an_inner_block(self):
        """A variable declared outside a try block and assigned the parsed URL in it"""
        self.check(
            'f(string url) {\n'
            '    hash<auto> purl;\n'
            '    try {\n'
            '        purl = parse_url(url);\n'
            '    } catch (hash<ExceptionInfo> ex) {\n'
            '        throw "X", "cannot be parsed";\n'
            '    }\n'
            '    throw "X", sprintf("%y", purl.protocol);\n'
            '    hash<UrlInfo> info;\n'
            '    try {\n'
            '        info = parse_url(url);\n'
            '    } catch () {\n'
            '    }\n'
            '    throw "X", sprintf("%y", info.protocol);\n'
            '}\n'
            'g() {\n'
            '    throw "X", sprintf("%y", purl.protocol);\n'
            '}\n',
            ["t.qm:8: purl.protocol", "t.qm:14: info.protocol"])

    def test_block_scope(self):
        """A tainted name is forgotten at the end of its block"""
        self.check(
            'a() {\n'
            '    string url = parse_url(u).protocol;\n'
            '}\n'
            'b(string url) {\n'
            '    throw "X", sprintf("%y", url);\n'
            '}\n',
            [])

    def test_ternary(self):
        """A parsed URL assigned from a branch of a conditional expression"""
        self.check(
            '*hash<auto> a = url ? parse_url(url) : NOTHING;\n'
            'throw "X", sprintf("%y", a.protocol);\n'
            '*hash<auto> b = !url ? NOTHING : parse_url(trim(url));\n'
            'throw "X", sprintf("%y", b.protocol);\n'
            '*string c = url ? parse_url(url).protocol : "http";\n'
            'throw "X", sprintf("%y", c);\n'
            '*string d = url ? parse_url(url).host : NOTHING;\n'
            'throw "X", sprintf("%y", d);\n',
            ["t.qm:2: a.protocol", "t.qm:4: b.protocol", "t.qm:6: c"])

    def test_quoted_key(self):
        """The protocol given with the quoted key ."protocol\""""
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("%y", uh."protocol");\n'
            'throw "X", sprintf("%y", parse_url(url)."protocol");\n'
            'string p = uh."protocol";\n'
            'throw "X", sprintf("%y", p);\n'
            'throw "X", sprintf("%y", get_masked_url_scheme(uh."protocol"));\n',
            ['t.qm:2: uh."protocol"', 't.qm:3: parse_url(url)."protocol"', "t.qm:5: p"])

    def test_member_field(self):
        """A message built into a member of a hash or an object and given later"""
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'hash<auto> e;\n'
            'e.desc = sprintf("scheme %y unknown", uh.protocol);\n'
            'throw "X", e.desc;\n'
            'e.other = sprintf("scheme %y unknown", get_masked_url_scheme(uh.protocol));\n'
            'throw "X", e.other;\n',
            ["t.qm:4: e.desc"])

    def test_print(self):
        """print() gives a message too"""
        self.check(
            'hash<UrlInfo> uh = parse_url(url);\n'
            'print(uh.protocol + "\\n");\n'
            'printf("%s\\n", uh.protocol);\n'
            'print(get_masked_url_scheme(uh.protocol));\n',
            ["t.qm:2: uh.protocol", "t.qm:3: uh.protocol"])

    def test_foreach_over_parsed_urls(self):
        """The variable of a foreach over a list of parsed URLs"""
        self.check(
            'f(list<string> urls) {\n'
            '    foreach hash<auto> h in (map parse_url($1), urls) {\n'
            '        throw "X", sprintf("%y", h.protocol);\n'
            '    }\n'
            '    foreach string u in (urls) {\n'
            '        throw "X", sprintf("%y", u);\n'
            '    }\n'
            '}\n',
            ["t.qm:3: h.protocol"])

    def test_qlib_messages(self):
        files = sorted(p for p in QLIB.rglob("*") if p.suffix in (".qm", ".qc") and p.is_file())
        self.assertGreater(len(files), 100, "the user modules are found")
        found = []
        for path in files:
            found += offenders_in(path.relative_to(QLIB).as_posix(), path.read_text(encoding="utf-8",
                                                                                     errors="replace"))
        self.assertEqual([], found, "the protocol of a parsed URL is given in a message without "
                         "get_masked_url_scheme(): it can hold the password of a URL without a scheme (qore#8912)")

    def test_allowed_entries_exist(self):
        for (rel, line), reason in ALLOWED.items():
            path = QLIB / rel
            self.assertTrue(path.is_file(), rel)
            lines = path.read_text(encoding="utf-8").splitlines()
            self.assertGreaterEqual(len(lines), line, "%s:%d: %s" % (rel, line, reason))
            self.assertRegex(lines[line - 1], r"\bprotocol\b", "%s:%d: %s" % (rel, line, reason))


if __name__ == "__main__":
    unittest.main()
