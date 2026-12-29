"""Every qlib connection that takes the ssl_ca_file option checks the CA file when it is created (qore#9124).

A connection class takes the option when its connection scheme has it: directly (an "ssl_ca_file" key with any
value, also a single option borrowed from another scheme), through the scheme or the options of another class that
has it (for example "HttpConnection::ConnectionScheme.options + {...}"), or through a constant that holds them,
(a constant named without a class in a class that declares a constant of that name is its own); only a reference to
all of another scheme's options that is itself the left operand of a subtraction of HttpConnection::TrustOptionNames
(which holds ssl_ca_file) does not take it, and every other reference in the same text still does (the blind review of
the GB delivery: one subtraction anywhere in a class exempted all of its references); a slice of another scheme's
options ("X::ConnectionScheme.options{...}", also "ConnectionScheme{"options"}{...}") is a borrow of the option
whatever names it (SmtpConnection took ssl_ca_file back by HttpConnection::ProtocolTrustOptionNames without the
check); options that come from a function or a global variable, which the scan cannot follow, are taken to hold the
option (fail closed) unless the class is in OPAQUE_ALLOWED with a reason; a class without a connection scheme of its
own takes the options of the class it inherits.  Such a class must call AbstractConnection::checkCaFileOption(opts.ssl_ca_file) in
every constructor (a call in a string or for another option does not count), or inherit a class whose every
constructor does, and must not change opts.ssl_ca_file after the check, so that a CA file that holds a private key or
no PEM certificate is refused for every connection that takes it (ServerSentEventConnection and DataStreamConnectionIo
took the options of other connections without the check).  The check is on the source: it errs on the side of
reporting a class, which then calls the check or is changed so that it is not reported.

A private key in CA certificates is found by one rule, HttpClientIo::http_client_ca_data_has_private_key(), on every
route (the blind review of the GB delivery: HttpConnection had kept a test of its own for a location); no other qlib
code names a private key label ("PRIVATE KEY") or calls SSLPrivateKey::hasPemPrivateKey(), but the functions of
PRIVATE_KEY_CODE_ALLOWED, each by its name with a reason.
"""

from functools import lru_cache
from pathlib import Path
import re
import unittest


QLIB = Path(__file__).resolve().parents[3] / "qlib"

STRING = r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\''
# comments, strings and the brackets that are matched
TOKEN = re.compile(r'#[^\n]*|/\*.*?\*/|' + STRING + r'|[{}()]', re.S)
CLASS = re.compile(r"\bclass\s+((?:\w+::)*\w+)\s*(?:inherits\s+([^{;]+?))?\s*\{")
CONSTRUCTOR = re.compile(r"\bconstructor\s*\(")
# the type of a typed constant or variable (ex: "list<string>", "hash<string, hash<ConnectionOptionInfo>>", "*hash")
TYPE = r"\*?(?:\w+::)*\w+(?:\s*<[^;=]*>)?"
OWN_SCHEME = re.compile(r"\bconst\s+(?:" + TYPE + r"\s+)?ConnectionScheme\s*=")
# the scheme constant of a class (its expression is read by const_expr())
SCHEME_CONST = re.compile(r"\bconst\s+(?:" + TYPE + r"\s+)?ConnectionScheme\s*=")
# the option as a key, with any value (an option info, a borrowed option, a plain hash)
DIRECT = re.compile(r'["\']ssl_ca_file["\']\s*:')
# another class's connection scheme; the members after it are read by scheme_refs()
SCHEME = re.compile(r'((?:\w+::)*\w+)::ConnectionScheme\b')
# a member access: .name, ."name", .'name' or {...} (a literal key, or any expression)
MEMBER = re.compile(r'\s*(?:\.\s*(?:(\w+)\b|"(\w+)"|\'(\w+)\')|(\{))')
# a chain of subtractions of named lists after all of a scheme's options (FtpConnection subtracts
# NegotiateOptionNames, then TrustOptionNames); a name with a member after it (TrustOptionNames[0]) is not a list
SUBTRACTIONS = re.compile(r'(?:\s*-\s*(?:\w+::)*\w+\b(?!\s*[\[{.(]))+')
# HttpConnection's trust option names, also qualified by its namespace
HTTP_TRUST = re.compile(r'-\s*(?:ConnectionProvider::)?HttpConnection::TrustOptionNames\b(?!\s*[\[{.(])')
# a constant at any level (a namespace constant of options, for example), also with a type; not the scheme of a class
# (its expression is read by const_expr())
CONST = re.compile(r"\bconst\s+(?:" + TYPE + r"\s+)?(\w+)\s*=")
# the tokens that end an expression: strings are skipped, a ";" ends it outside brackets
EXPR_TOKEN = re.compile(STRING + r"|[{}()\[\];]", re.S)
# what options can come from that the scan does not follow: a call of a function or a method (a static method of
# another class, a module function), a global variable, an old-style variable
CALL = re.compile(r"(?<![\w.$])((?:\w+::)*\w+)\s*\(")
# a call of a method of an object (ex: Class::forName("X").getConstant("ConnectionScheme").getValue())
METHOD_CALL = re.compile(r"\.\s*\w+\s*\(")
OUR_DEF = re.compile(r"\bour\s+(?:" + TYPE + r"\s+)?(\w+)\s*[=;]")
# the text of a regular expression (ex: "=~ /^(token|x)$/"), which is not code
REGEX = re.compile(r"(?:[=!]~|\bregex\w*\s*\()\s*(?:[sx]|tr)?/(?:\\.|[^/\\\n])*/(?:(?:\\.|[^/\\\n])*/)?")
# connection classes whose scheme calls a function or names a global variable and that do not take ssl_ca_file:
# {class name: reason}
OPAQUE_ALLOWED = {}
# the functions that a scheme can call: they give no options but those of their arguments, which the scan reads
# {function name: reason}
SAFE_FUNCTIONS = {
    "connection_scheme_presentation": "adds the presentation fields of the scheme that it is given and keeps the keys "
    "of its options (DataProvider::ConnectionPresentation::prepareScheme()), which are in its argument",
    "connection_option_override": "gives one option: the option of its first argument with the changes of its "
    "second (base + changes)",
    "forName": "Class::forName() gives the class of the \"cls\" member",
    "sprintf": "gives a string",
    "inlist": "gives a boolean",
}
# the check of the option itself, in code (strings are blanked before this is searched)
CHECK = re.compile(r"\bcheckCaFileOption\s*\(\s*opts\s*\.\s*ssl_ca_file\s*\)")
# a change of the option in opts: an assignment to it, or an assignment to opts that names it
WRITE = re.compile(r'\bopts\s*(?:\.\s*ssl_ca_file\b|\{\s*["\']ssl_ca_file["\']\s*\})\s*(?:[-+*/|&^]|\?\*|\?\?)?=(?!=)'
                   r'|\bopts\s*(?:\+=|=(?!=))[^;]*["\']ssl_ca_file["\']')
ROOT = "AbstractConnection"


def strip_comments(source):
    """Returns the source with its comments blanked out (strings are kept)."""
    def blank(match):
        text = match.group()
        return re.sub(r"[^\n]", " ", text) if text[0] in "#/" else text
    return re.sub(r'#[^\n]*|/\*.*?\*/|' + STRING, blank, source, flags=re.S)


@lru_cache(maxsize=None)
def blank_strings(source):
    """Returns the source with the contents of its strings blanked out."""
    return re.sub(STRING, lambda m: m.group()[0] + re.sub(r"[^\n]", " ", m.group()[1:-1]) + m.group()[-1], source,
                  flags=re.S)


def match_bracket(source, pos):
    """Returns the offset after the bracket that closes the one at pos ("{" or "("), skipping strings."""
    opening = source[pos]
    closing = "}" if opening == "{" else ")"
    depth = 0
    for token in TOKEN.finditer(source, pos):
        text = token.group()
        if text == opening:
            depth += 1
        elif text == closing:
            depth -= 1
            if not depth:
                return token.end()
    return len(source)


def const_expr(text, pos):
    """Returns the expression that starts at pos up to the ";" that ends it, outside strings and brackets (a ";" in
    a string, such as a description, does not end it)"""
    depth = 0
    for token in EXPR_TOKEN.finditer(text, pos):
        t = token.group()
        if t in "{([":
            depth += 1
        elif t in "})]":
            depth -= 1
            if depth < 0:
                return text[pos:token.start()]
        elif t == ";" and not depth:
            return text[pos:token.start()]
    return text[pos:]


def scheme_expr(body):
    """Returns the expression of the scheme constant of a class body, or None"""
    m = SCHEME_CONST.search(body)
    return const_expr(body, m.end()) if m else None


@lru_cache(maxsize=None)
def names_option(text):
    """True if the text names the option as a key"""
    return bool(DIRECT.search(text))


@lru_cache(maxsize=None)
def words(text):
    """The words (names) of a text"""
    return frozenset(re.findall(r"\w+", text))


@lru_cache(maxsize=None)
def scheme_refs(text):
    """The uses of other schemes in the text (see scheme_uses()), as a tuple"""
    return tuple(scheme_uses(text))


def scheme_uses(text):
    """Yields (class name, discounted) for each use of another class's connection scheme in the text that can take
    ssl_ca_file: all of the scheme or of its options, a slice of its options or its ssl_ca_file option; discounted is
    True for a use of all of its options that is the left operand of a subtraction of
    HttpConnection::TrustOptionNames (it takes none of the trust options).  Another member of the scheme
    (X::ConnectionScheme.display_name) and a single other option (X::ConnectionScheme.options.ssl_verify_cert) are
    not a use; a member named by an expression is."""
    if "::ConnectionScheme" not in text:
        return
    for m in SCHEME.finditer(text):
        pos = m.end()
        # the member of the scheme
        a = MEMBER.match(text, pos)
        if a and not a.group(4):
            name = a.group(1) or a.group(2) or a.group(3)
            if name != "options":
                continue
            pos = a.end()
        elif a:
            # {...}: "options" or an expression
            close = match_bracket(text, a.end() - 1)
            key = text[a.end():close - 1].strip()
            if not re.fullmatch(r'"options"|\'options\'', key):
                if re.fullmatch(r'"\w+"|\'\w+\'', key):
                    continue
                yield m.group(1), False
                continue
            pos = close
        else:
            # all of the scheme
            yield m.group(1), False
            continue
        # the options: an option or a slice of them
        a = MEMBER.match(text, pos)
        if a and not a.group(4):
            if (a.group(1) or a.group(2) or a.group(3)) == "ssl_ca_file":
                yield m.group(1), False
            continue
        if a:
            yield m.group(1), False
            continue
        # all of the options: discounted only as the left operand of a subtraction of the trust options
        sub = SUBTRACTIONS.match(text, pos)
        yield m.group(1), bool(sub and HTTP_TRUST.search(sub.group()))


class ClassInfo:
    def __init__(self, name, parents, body, path):
        self.name = name
        # the qualified names of the base classes
        self.parents = parents
        self.body = body
        self.path = path
        # the constructors' bodies, and the same with their strings blanked out (of the same length)
        self.constructors = []
        self.blanked = []
        # the body without the constructors' bodies
        rest, last = [], 0
        for ctor in CONSTRUCTOR.finditer(body):
            end = match_bracket(body, ctor.end() - 1)
            # the base class constructor arguments come before the body
            brace = body.find("{", end)
            semi = body.find(";", end)
            if brace < 0 or (0 <= semi < brace and not body[end:semi].strip().startswith(":")):
                continue
            close = match_bracket(body, brace)
            self.constructors.append(body[brace:close])
            self.blanked.append(blank_strings(body[brace:close]))
            rest.append(body[last:brace])
            last = close
        rest.append(body[last:])
        self.outside = "".join(rest)

    def __repr__(self):
        return f"{self.path}: {self.name}"


def scan_classes(sources):
    """Returns ({simple name: [ClassInfo]}, {constant name: [(expression, owner)]}, {names of global variables}) for
    the given {path: source} sources; the owner of a constant is the simple name of the class that
    declares it, or None for a namespace constant"""
    classes, consts, opaque = {}, {}, set()
    for path, source in sources.items():
        text = strip_comments(source)
        opaque.update(OUR_DEF.findall(blank_strings(text)))
        spans = []
        for m in CLASS.finditer(text):
            start = m.end() - 1
            end = match_bracket(text, start)
            body = text[start:end]
            parents = []
            for parent in (m.group(2) or "").split(","):
                parent = re.sub(r"\b(?:private|public)(?::\w+)?\b", "", parent).strip()
                if parent:
                    parents.append(parent)
            name = m.group(1).split("::")[-1]
            classes.setdefault(name, []).append(ClassInfo(name, parents, body, path))
            spans.append((start, end, name))
        for m in CONST.finditer(text):
            if m.group(1) != "ConnectionScheme" and not OWN_SCHEME.match(text, m.start()):
                # the innermost class around the constant
                owner = max(((s, n) for s, e, n in spans if s <= m.start() < e), default=(0, None))[1]
                consts.setdefault(m.group(1), []).append((const_expr(text, m.end()), owner))
    return classes, consts, opaque


def resolve(classes, qualified):
    """Returns the classes that a qualified name can name: a name with a namespace prefers the classes of the module
    of that name (qlib/<Namespace>.qm or qlib/<Namespace>/)"""
    parts = qualified.split("::")
    found = classes.get(parts[-1], [])
    if len(parts) > 1 and len(found) > 1:
        ns = parts[-2]
        same = [c for c in found if re.split(r"[/.]", c.path)[0] == ns]
        if same:
            return same
    return found


def unchecked_connections(scanned):
    """Returns the connection classes that take ssl_ca_file but do not check it in every constructor (or change it
    after the check), and the names of the classes that take it."""
    classes, consts, opaque_names = scanned
    infos = [c for cs in classes.values() for c in cs]
    memo_conn, memo_check = {}, {}

    def is_connection(c, seen=()):
        if c.name == ROOT:
            return True
        if id(c) in seen:
            return False
        if id(c) not in memo_conn:
            memo_conn[id(c)] = any(p.split("::")[-1] == ROOT or is_connection(b, seen + (id(c),))
                                   for p in c.parents for b in resolve(classes, p))
        return memo_conn[id(c)]

    def own_checks(c):
        # every own constructor calls the check after its last change of the option
        def checked(ctor, blanked):
            calls = [m.start() for m in CHECK.finditer(blanked)]
            writes = [m.start() for m in WRITE.finditer(ctor)]
            return bool(calls) and (not writes or max(calls) > max(writes))
        return bool(c.constructors) and all(checked(*b) for b in zip(c.constructors, c.blanked))

    def is_checked(c, seen=()):
        # no change of the option outside its constructors, and its base class checks in every constructor and it
        # does not change the option in its own, or every one of its own constructors checks
        if id(c) in seen:
            return False
        if id(c) not in memo_check:
            writes = any(WRITE.search(b) for b in c.constructors)
            memo_check[id(c)] = not WRITE.search(c.outside) and (
                own_checks(c)
                or (not writes and any(resolve(classes, p) and all(is_checked(b, seen + (id(c),))
                                                                    for b in resolve(classes, p))
                                       for p in c.parents)))
        return memo_check[id(c)]

    # the classes that declare each constant
    owners = {name: {o for e, o in exprs} for name, exprs in consts.items()}

    # the names of the constants of each set of constants, for refers_const()
    names_of = {}

    def refers_const(text, owner, offer_consts):
        # a constant named without a class in the class that declares one of that name is its own (a class's
        # "ConnectionOptions" is not another class's); a qualified name is the constant of that class if it declares
        # one; any other name can be any constant of that name
        key = id(offer_consts)
        if key not in names_of or names_of[key][0] != len(offer_consts):
            names_of[key] = (len(offer_consts), {n for n, o in offer_consts})
        for name in names_of[key][1] & words(text):
            for m in re.finditer(r"(?:\b(\w+)\s*::\s*)?\b" + name + r"\b", text):
                cls = m.group(1)
                if cls is not None and cls in owners[name]:
                    scope = cls
                elif cls is None and owner is not None and owner in owners[name]:
                    scope = owner
                else:
                    return True
                if (name, scope) in offer_consts:
                    return True
        return False

    # HttpConnection's TrustOptionNames must hold ssl_ca_file for its subtraction to remove the option
    trust_holds_ca = bool(consts.get("TrustOptionNames")) and all(
        '"ssl_ca_file"' in e for e, o in consts["TrustOptionNames"] if o == "HttpConnection") and any(
        o == "HttpConnection" for e, o in consts["TrustOptionNames"])

    def refers(text, owner, offers, offer_consts):
        # each use of another scheme counts, but a use of all of its options that is the left operand of a
        # subtraction of HttpConnection::TrustOptionNames (SmtpConnection's and FtpConnection's shapes)
        return (names_option(text)
                or any(id(b) in offers for name, discounted in scheme_refs(text)
                       if not (discounted and trust_holds_ca) for b in resolve(classes, name))
                or refers_const(blank_strings(text), owner, offer_consts))

    def code_of(text):
        return REGEX.sub(" ", blank_strings(text))

    def opaque(code):
        # a call of a function or a method but a safe one, a global variable or an old-style variable, which the
        # scan does not follow
        return ("$" in code
                or METHOD_CALL.search(code)
                or any(m.group(1).split("::")[-1] not in SAFE_FUNCTIONS for m in CALL.finditer(code))
                or any(m.group(1) in opaque_names for m in re.finditer(r"(?<![\w.$])(?:\w+::)*(\w+)\b", code)))

    # the constants whose value the scan cannot follow, and those that name one, to a fixed point
    opaque_consts = {(name, owner) for name, exprs in consts.items() for e, owner in exprs if opaque(code_of(e))}
    changed = True
    while changed:
        changed = False
        for name, exprs in consts.items():
            for e, owner in exprs:
                if (name, owner) not in opaque_consts and refers_const(code_of(e), owner, opaque_consts):
                    opaque_consts.add((name, owner))
                    changed = True

    def opaque_scheme(c):
        # the scheme of a class whose options the scan cannot follow
        scheme = scheme_expr(c.body)
        if scheme is None or c.name in OPAQUE_ALLOWED:
            return False
        code = code_of(scheme)
        return opaque(code) or refers_const(code, c.name, opaque_consts)

    # the classes and the constants that take the option, to a fixed point
    offers, offer_consts = set(), set()
    changed = True
    while changed:
        changed = False
        for name, exprs in consts.items():
            for e, owner in exprs:
                if (name, owner) not in offer_consts and refers(e, owner, offers, offer_consts):
                    offer_consts.add((name, owner))
                    changed = True
        for c in infos:
            if id(c) in offers:
                continue
            if (refers(c.body, c.name, offers, offer_consts)
                    or opaque_scheme(c)
                    or (not OWN_SCHEME.search(c.body)
                        and any(id(b) in offers for p in c.parents for b in resolve(classes, p)))):
                offers.add(id(c))
                changed = True
    offering = [c for c in infos if id(c) in offers]
    return (sorted(repr(c) for c in offering if is_connection(c) and not is_checked(c)),
            {c.name for c in offering})


# the functions whose code may name a private key label or call SSLPrivateKey::hasPemPrivateKey(): {path: {function:
# reason}}
PRIVATE_KEY_CODE_ALLOWED = {
    "DataProvider/SensitiveOptionEntries.qc": {
        "sensitive_text_has_private_key": "hides an option value with a private key block, also one that is cut off",
    },
    "HttpClientIo/HttpClientIo.qm": {
        "http_client_ca_data_has_private_key": "the one rule of every CA certificate option (qore#9124)",
    },
    "Logger.qm": {
        "log_mask_data_intern": "masks the key of a PEM private key block in a log message",
    },
}
PRIVATE_KEY = re.compile(r"PRIVATE KEY|hasPemPrivateKey")
# a comment block or a string (skipped), or a "#", which starts a comment only as the first text of its line here (a
# "#" in a regular expression does not hide the rest of its line)
COMMENT_SCAN = re.compile(r"/\*|" + STRING + r"|#", re.S)
SUB_DEF = re.compile(r"\bsub\s+(\w+)\s*\(")


def comment_spans(source):
    """Returns the (start, end) spans of the comments of the source: blocks, and lines that start with "#"""
    spans, pos = [], 0
    while True:
        m = COMMENT_SCAN.search(source, pos)
        if not m:
            return spans
        t = m.group()
        if t == "/*":
            end = source.find("*/", m.end())
            end = len(source) if end < 0 else end + 2
            spans.append((m.start(), end))
            pos = end
        elif t == "#":
            line = source.rfind("\n", 0, m.start()) + 1
            if source[line:m.start()].strip():
                pos = m.end()
                continue
            end = source.find("\n", m.start())
            end = len(source) if end < 0 else end
            spans.append((m.start(), end))
            pos = end
        else:
            pos = m.end()


def private_key_code(sources):
    """Returns "path:line" for each use of a private key label or of SSLPrivateKey::hasPemPrivateKey() in the code of
    the given {path: source} sources, outside the functions of PRIVATE_KEY_CODE_ALLOWED"""
    found = []
    for path, source in sources.items():
        if not PRIVATE_KEY.search(source):
            continue
        comments = comment_spans(source)
        # the bodies of the allowed functions of the file
        allowed, text = [], strip_comments(source)
        for m in SUB_DEF.finditer(text):
            if m.group(1) in PRIVATE_KEY_CODE_ALLOWED.get(path, {}):
                close = match_bracket(text, m.end() - 1)
                brace = text.find("{", close)
                if brace >= 0:
                    allowed.append((brace, match_bracket(text, brace)))
        for m in PRIVATE_KEY.finditer(source):
            if any(a <= m.start() < b for a, b in comments + allowed):
                continue
            found.append(f"{path}:{source.count(chr(10), 0, m.start()) + 1}")
    return found


def read_qlib(root):
    return {str(p.relative_to(root)): p.read_text(errors="replace") for p in sorted(root.rglob("*"))
            if p.suffix in (".qm", ".qc")}


BASE = '''
class AbstractConnection { constructor() {} }
class HttpConnection inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_ca_file": <ConnectionOptionInfo>{"type": "string"},
    }}; const list<string> TrustOptionNames = ("ssl_ca_file", "ssl_ca_path");
    const ProtocolTrustOptionNames = ("ssl_ca_file",); }
    constructor(string n) { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
    constructor(hash<auto> c) : AbstractConnection() { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
}
'''

# the shapes that an earlier version of this check did not report (the fu4 security review): each class takes the
# option and is not checked
EVASIONS = {
    "a borrowed single option": '''
class E1 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_ca_file": HttpConnection::ConnectionScheme.options.ssl_ca_file,
    }}; }
    constructor(string n) {}
}''',
    "a borrowed single option, quoted": '''
class E2 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_ca_file": HttpConnection::ConnectionScheme.options."ssl_ca_file",
    }}; }
    constructor(string n) {}
}''',
    "a namespace constant of options": '''
const MyOpts = HttpConnection::ConnectionScheme.options;
class E3 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": MyOpts + {}}; }
    constructor(string n) {}
}''',
    "an option without the ConnectionOptionInfo cast": '''
class E4 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_ca_file": {"type": "string"},
    }}; }
    constructor(string n) {}
}''',
    "options from a static method": '''
class E5 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": E5::opts()}; }
    static hash<auto> opts() { return HttpConnection::ConnectionScheme.options; }
    constructor(string n) {}
}''',
    "the check only in a string": '''
class E6 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    constructor(string n) { string s = "checkCaFileOption(opts.ssl_ca_file)"; }
}''',
    "the check of another option": '''
class E7 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    constructor(string n) { AbstractConnection::checkCaFileOption(opts.ssl_ca_path); }
}''',
    "a subclass that changes the option after its checked base": '''
class E8 inherits HttpConnection {
    constructor(string n) : HttpConnection(n) { opts.ssl_ca_file = opts.other; }
}''',
    "the option added in a constructor": '''
class E9 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {}}; }
    constructor(string n) { opts += {"ssl_ca_file": "x"}; }
}''',
    "the option changed in a method after a checked constructor": '''
class E10 inherits HttpConnection {
    constructor(string n) : HttpConnection(n) {}
    setCa(string f) { opts{"ssl_ca_file"} = f; }
}''',
    "the option changed after the check in the same constructor": '''
class E11 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    constructor(string n) { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); opts.ssl_ca_file = n; }
}''',
    "the option taken back by a constant after the trust options are subtracted (SmtpConnection's shape)": '''
class E12 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames)
            + HttpConnection::ConnectionScheme.options{HttpConnection::ProtocolTrustOptionNames} + {},
    }; }
    constructor(string n) {}
}''',
    "a slice by a constant of the class itself": '''
class E13 inherits AbstractConnection {
    public {
        const Names = ("ssl_ca_file",);
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options{Names}};
    }
    constructor(string n) {}
}''',
    # the shapes of the blind review of the GB delivery (X1-X9): a subtraction of the trust options exempted every
    # use of another scheme in the class
    "X1: the trust options subtracted, then all of the options added": '''
class X1 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames)
            + HttpConnection::ConnectionScheme.options,
    }; }
    constructor(string n) {}
}''',
    "X2: the trust options subtracted, then a constant of the options added": '''
const AllOpts = HttpConnection::ConnectionScheme.options;
class X2 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames) + AllOpts,
    }; }
    constructor(string n) {}
}''',
    "X3: a subtraction of the trust options in another method": '''
class X3 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    constructor(string n) {}
    private hash<auto> noTrust() { return opts - HttpConnection::TrustOptionNames; }
}''',
    "X4: options from a function": '''
sub my_opts() { return HttpConnection::ConnectionScheme.options; }
class X4 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": my_opts()}; }
    constructor(string n) {}
}''',
    "X5: options from a global variable": '''
our hash<auto> MyOpts = HttpConnection::ConnectionScheme.options;
class X5 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": MyOpts}; }
    constructor(string n) {}
}''',
    "X6: a slice of ConnectionScheme{\"options\"}": '''
class X6 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames)
            + HttpConnection::ConnectionScheme{"options"}{HttpConnection::ProtocolTrustOptionNames},
    }; }
    constructor(string n) {}
}''',
    "X7: the subtraction in another constant, then all of the options added": '''
class X7 inherits AbstractConnection {
    public {
        const Base = HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames;
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": Base + HttpConnection::ConnectionScheme.options};
    }
    constructor(string n) {}
}''',
    "X8: a subtraction of the class's own TrustOptionNames": '''
class X8 inherits AbstractConnection {
    public {
        const TrustOptionNames = ("ssl_ca_path",);
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options
            - TrustOptionNames};
    }
    constructor(string n) {}
}''',
    "X9: the trust options subtracted, then the scheme of a subclass added": '''
class X9 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames)
            + Sub9::ConnectionScheme.options,
    }; }
    constructor(string n) {}
}
class Sub9 inherits HttpConnection { constructor(string n) : HttpConnection(n) {} }''',
    "the options as a quoted member": '''
class Q1 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme."options"}; }
    constructor(string n) {}
}''',
    "a member of the scheme named by an expression": '''
class Q2 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme{"opt" + "ions"}}; }
    constructor(string n) {}
}''',
    "a subtraction of one trust option name": '''
class Q3 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options
        - HttpConnection::TrustOptionNames[1]}; }
    constructor(string n) {}
}''',
    "a typed constant of the options": '''
class Q4 inherits AbstractConnection {
    public {
        const hash<string, hash<ConnectionOptionInfo>> Opts = HttpConnection::ConnectionScheme.options;
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": Opts};
    }
    constructor(string n) {}
}''',
    "options from a function in the argument of a pass-through function": '''
sub q6_opts() { return HttpConnection::ConnectionScheme.options; }
class Q6 inherits AbstractConnection {
    public { const ConnectionScheme = connection_scheme_presentation("Q6", "q6", "en", <ConnectionSchemeInfo>{
        "options": q6_opts(),
    }); }
    constructor(string n) {}
}
sub connection_scheme_presentation(string o, string i, string l, hash<auto> info) { return info; }''',
    "options from a static method of another class": '''
class Q7 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": Q7Opts::get() + {}}; }
    constructor(string n) {}
}
class Q7Opts { static hash<auto> get() { return HttpConnection::ConnectionScheme.options; } }''',
    "a reference after a \";\" in a string of a constant": '''
class Q9 inherits AbstractConnection {
    public {
        const Opts = {"x": {"desc": "one; two"}} + HttpConnection::ConnectionScheme.options;
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": Opts};
    }
    constructor(string n) {}
}''',
    "options by reflection": '''
class Q10 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": Class::forName("HttpConnection").getConstant("ConnectionScheme").getValue().options,
    }; }
    constructor(string n) {}
}''',
    "options from an old-style variable": '''
class Q8 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": $opts}; }
    constructor(string n) {}
}''',
    "options from a function through a constant": '''
sub q5_opts() { return HttpConnection::ConnectionScheme.options; }
const Q5Opts = q5_opts();
class Q5 inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": Q5Opts}; }
    constructor(string n) {}
}''',
}


class CaFileOptionChecksTest(unittest.TestCase):
    def check(self, source):
        return unchecked_connections(scan_classes({"t.qc": BASE + source}))[0]

    def test_qlib(self):
        """Every qlib connection that takes ssl_ca_file checks it."""
        failures, offers = unchecked_connections(scan_classes(read_qlib(QLIB)))
        self.assertFalse(failures, "connections that take ssl_ca_file without checkCaFileOption() in every "
                         "constructor:\n" + "\n".join(failures))
        # the premise: the scan finds the connections that take the option
        for name in ("HttpConnection", "HttpBasedConnection", "RestConnection", "JsonRpcConnection",
                     "WebSocketConnectionObject", "ServerSentEventConnection", "DataStreamConnectionIo",
                     "McpConnection", "ImapConnection", "Pop3Connection", "MllpConnection", "RedisConnection",
                     "MemcachedConnection", "SmtpConnection", "ConnectConnection", "FtpConnection"):
            self.assertIn(name, offers)
        # connections whose own constant has the name of another class's constant that holds the option
        for name in ("DatasourceConnection", "MongoDbConnection"):
            self.assertNotIn(name, offers)

    def test_unchecked_scheme_user(self):
        """A connection that takes another scheme's options without the check is reported."""
        self.assertEqual(["t.qc: Sse"], self.check('''
class Sse inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": HttpConnection::ConnectionScheme.options + {"data": <ConnectionOptionInfo>{}},
    }; }
    constructor(string n) {}
    constructor(hash<auto> c) { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
}'''))

    def test_direct_option(self):
        """A connection that declares the option itself without the check is reported."""
        self.assertEqual(["t.qc: Own"], self.check('''
class Own inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_ca_file": <ConnectionOptionInfo>{},
    }}; }
}'''))

    def test_evasions(self):
        """Each shape of the security review is reported."""
        for what, source in EVASIONS.items():
            name = re.search(r"\bclass\s+(\w+)", source).group(1)
            self.assertEqual(["t.qc: " + name], self.check(source), what)

    def test_checked(self):
        """The check in every constructor, an inherited check and a removed option are not reported."""
        self.assertEqual([], self.check('''
class Checked inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    # a comment with constructor() {}
    constructor(string n) : AbstractConnection() { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
}
class Derived inherits private:internal HttpConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
    constructor(string n) : HttpConnection(n) {}
}
class Rechecked inherits HttpConnection {
    constructor(string n) : HttpConnection(n) {
        opts.ssl_ca_file = n;
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }
}
class NoTrust inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::TrustOptionNames),
    }; }
}
class NoTrustChain inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{
        "options": (HttpConnection::ConnectionScheme.options - HttpConnection::NegotiateOptionNames
            - ConnectionProvider::HttpConnection::TrustOptionNames) + {"x": <ConnectionOptionInfo>{}},
    }; }
}
class OtherMember inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {},
        "desc": HttpConnection::ConnectionScheme{"short_desc"} + HttpConnection::ConnectionScheme."display_name"}; }
}
class Checked2 inherits AbstractConnection {
    # a function in the scheme of a class that checks the option is not reported
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": my_checked_opts()}; }
    constructor(string n) { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
}
class OneOption inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": {
        "ssl_verify_cert": HttpConnection::ConnectionScheme.options.ssl_verify_cert,
    }}; }
}
class NotAConnection {
    hash<auto> f(hash<auto> o) { return o{keys HttpConnection::ConnectionScheme.options}; }
}'''))

    def test_constant_scope(self):
        """A class's own constant is not another class's constant of the same name."""
        self.assertEqual(["t.qc: Other"], self.check('''
class WithCa inherits AbstractConnection {
    public { const Opts = {"ssl_ca_file": <ConnectionOptionInfo>{}}; }
    constructor(string n) { AbstractConnection::checkCaFileOption(opts.ssl_ca_file); }
}
class Own inherits AbstractConnection {
    public {
        const ConnectionScheme = <ConnectionSchemeInfo>{"options": Opts};
        const Opts = {"codec": <ConnectionOptionInfo>{}};
    }
    constructor(string n) {}
}
class Other inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": WithCa::Opts}; }
    constructor(string n) {}
}'''))

    def test_inherited_scheme(self):
        """A class without a scheme of its own takes its base class's options."""
        self.assertEqual(["t.qc: Base", "t.qc: Sub"], self.check('''
class Base inherits AbstractConnection {
    public { const ConnectionScheme = <ConnectionSchemeInfo>{"options": HttpConnection::ConnectionScheme.options}; }
}
class Sub inherits Base { constructor() {} }'''))


class PrivateKeyRuleTest(unittest.TestCase):
    def test_qlib(self):
        """No qlib code but the allowed functions names a private key label or calls hasPemPrivateKey()."""
        found = private_key_code(read_qlib(QLIB))
        self.assertFalse(found, "qlib code outside http_client_ca_data_has_private_key() that tests for a private "
                         "key:\n" + "\n".join(found))
        # the premise: the allowed functions exist and name it
        sources = read_qlib(QLIB)
        for path, functions in PRIVATE_KEY_CODE_ALLOWED.items():
            for name in functions:
                self.assertRegex(sources[path], r"\bsub\s+" + name + r"\s*\(")

    def test_shapes(self):
        """A label or a call in code is reported; in a comment or in an allowed function it is not."""
        found = private_key_code({
            "HttpClientIo/HttpClientIo.qm": '''
# a comment: PRIVATE KEY
/** a block: -----BEGIN PRIVATE KEY----- */
public bool sub http_client_ca_data_has_private_key(data c) { return c =~ /PRIVATE KEY/ || SSLPrivateKey::hasPemPrivateKey(c); }
bool sub other(string c) {
    return c =~ /-----BEGIN [A-Z ]*PRIVATE KEY-----/;
}
bool sub other2(string c) { return SSLPrivateKey::hasPemPrivateKey(c); }
bool sub other3(string c) { return c =~ /#|PRIVATE KEY/; }
string sub other4() { return "a/*b"; } bool sub other5(string c) { return c =~ /PRIVATE KEY/; } # */
''',
            "ConnectionProvider/HttpConnection.qc": '''
bool sub http_client_ca_data_has_private_key(string c) { return c =~ /PRIVATE KEY/; }
''',
        })
        self.assertEqual(["HttpClientIo/HttpClientIo.qm:6", "HttpClientIo/HttpClientIo.qm:8",
                          "HttpClientIo/HttpClientIo.qm:9", "HttpClientIo/HttpClientIo.qm:10",
                          "ConnectionProvider/HttpConnection.qc:2"], found)


if __name__ == "__main__":
    unittest.main()
