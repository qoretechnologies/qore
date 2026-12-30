#!/usr/bin/env python3
"""Every client that qlib creates from another client gets the URL path mask of that client (qore#8810).

A REST client can have a URL path mask (RestClientIo::setUrlPathMask(), RestClient::setUrlPathMask()), which masks the
secret segments of its URL paths in its exceptions and logs.  A client created from another client (from its options,
getConstructorOptions(), from its URL, getUrl(), or with its connection manager, getConnectionManager()) masks as that
client does only if it is created with the url_path_mask_source constructor option of RestClientIo, or is given the
mask with RestClientIo::inheritUrlPathMaskFrom().  The mask itself is given to no code outside of the client classes.

The check finds the objects that the methods of the classes in qlib (.qm and .qc files) create (new, create_object(), a
declaration with arguments or a create...Client() factory) from the options, URL or connection manager of another
object (getConstructorOptions(), getUrl(), getConnectionManager()), directly, through a variable or through a method
that returns them.  It fails for each method with such a creation that ALLOWED does not list with its reason, unless
an argument of the creation has the option at that point of the method (a variable that the option is set in and not
removed from, a hash literal that sets it, or a method that returns options with it), the class of the object sets the
option in its constructor (with the source argument given, for a class that sets it only when a source is given), or
the object is created in a variable that inheritUrlPathMaskFrom() is called on; the option set to NOTHING (also in
parentheses) is no source, and takes the option away from the options that it is added to or set in.  A static scan
cannot tell the value of an expression: the option set to a variable or a call whose value is NOTHING counts as a
source, so a source is given as an object, never as a value that can be NOTHING.  It also fails if a client class has a
method that gives the mask out, and if the constructor body of a subclass of RestClientIo makes a call that
CONSTRUCTOR_CALLS does not list by the class that defines the method that it runs (a call of another method of the
class hierarchy is followed into each method with that name), or creates a client whose options do not have the
url_path_mask_source option at that point: a request is made there only with constructorLogin(), which masks the
exceptions of the login with the mask of the client, by a client created with that option, whose constructor masks
its exceptions with the mask of its source, or in a body whose first statement masks its exceptions.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_lent_connection_source as lent  # noqa: E402
from test_lent_connection_source import strip_code  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a call that derives a client from another object's options or manager
DERIVE_RE = re.compile(r"[\w)\]]\s*\.\s*(getConstructorOptions|getConnectionManager)\s*\(")
# a call of getUrl() on another object
URL_RE = re.compile(r"[\w)\]]\s*\.\s*getUrl\s*\(")
# the mechanism; the option is a string, which strip_code() empties, so it is replaced by a token first
OPTION_TOKEN = "URL_PATH_MASK_SOURCE_OPTION"
MECHANISM_RE = re.compile(r"\b" + OPTION_TOKEN + r"\b|\binheritUrlPathMaskFrom\s*\(")
# the option set to no source (NOTHING), which gives no mask: a token of its own, which is not the mechanism, and which
# takes the option away from the options that it is added to or set in
NO_SOURCE_TOKEN = "URL_PATH_MASK_SOURCE_NONE"
NO_SOURCE_RE = re.compile(r"\b" + OPTION_TOKEN + r"(?=\s*(?::|=(?!=))\s*(?:\(\s*)*(?:NOTHING|nothing|NULL)\b)")
# a copy of a client, which has its mask (RestClientIo::copyWithUrl(), RestClient::copyWithUrl())
COPY_RE = re.compile(r"\bcopyWithUrl\s*\(")
# classes that are given a connection manager and are no clients: they send nothing and give no diagnostics
NO_CLIENTS = {"HttpClientRequestScope"}

# methods that call getConstructorOptions(), getConnectionManager() or getUrl() on another object and create objects
# that are not clients derived from it: (file relative to qlib, class, method) -> reason
ALLOWED = {
    ("AssemblyAiRestClient.qm", "AssemblyAiRestClientIo", "openWebSocket"):
        "a WebSocketClient on the URL of a service client, which sends the connection key in a header; it is not a "
        "REST client and has no URL path mask",
    ("BedrockRestClient.qm", "BedrockRestConnection", "pingImpl"):
        "the control-plane client of the connection's ping, created from the connection, not from a masked client",
    # the request operations of a client use its own manager and create connectors of the client, whose errors leave
    # through the request paths of the client, which mask them
    ("RestClientIo.qm", "RestClientIoAsyncRequestOperation", "continuePollIntern"):
        "a connector of the client itself, on its manager",
    ("RestClientIo.qm", "RestClientIoSseObservableStartOperation", "handleResponseStart"):
        "a connector of the client itself, on its manager",
}

# the calls that the constructor bodies of the subclasses of RestClientIo may make without a request: a request in the
# constructor body of a subclass is made with constructorLogin(), which masks its exceptions with the URL path mask
# that the client has from its construction (url_path_mask_source); the other calls are listed with what they do; a
# client (RestClientIo or a subclass) that a constructor body creates is not listed: it must be created with options
# that have url_path_mask_source, as its constructor then masks its exceptions with the mask of the source
CONSTRUCTOR_CALLS = {
    "RestClientIo::constructorLogin": "the login of the constructor, whose exceptions are masked",
    # methods of RestClientIo that set or return options
    "RestClientIo::setConnectionPath": "sets an option",
    "RestClientIo::addDefaultHeaders": "sets an option",
    "RestClientIo::getUrl": "returns the URL",
    "RestClientIo::getValidator": "returns the schema validator",
    # methods of the client classes that compute options or set them
    "AzureOpenAiRestClientBase::getProjectPath": "parses a URL",
    "BgeM3RestClientBase::initModel": "reads options",
    "SGLangRestClientBase::initModel": "reads options",
    "CdsRestClientBase::getApiSettings": "computes options",
    "DropboxRestClientBase::isContentUrl": "parses a URL",
    "EmpathicBuildingRestClientIo::getCredentials": "reads options",
    "SendCloudRestClientIo::getCredentials": "reads options",
    "FireworksRestClientBase::getOptions": "computes options",
    "WooCommerceRestClientIo::getOptions": "computes options",
    "TransformProof::get": "takes the creator proof for the Transform host, from the class's own URL pairs",
    "LinkedInRestClientBase::resolveVersion": "reads options",
    "LinkedInRestClientBase::setLinkedInVersion": "sets an option",
    "SalesforceRestClientIo::setHeaders": "sets the default headers",
    "OptionHelper::getString": "reads an option",
    "TableauSessions::getClientKey": "computes a digest of the options",
    "DataStreamClientIo::addDefaultHeaders": "sets an option",
    "DataStreamClientIo::setProtocol": "sets an option",
    "RestClientIo::getDefaultHeaders": "returns options",
    "RestClientIo::replaceCustomAuthHeader": "lets the next token replace the Authorization header; sets a member",
    "BedrockRestConnection::getControlPlaneUrl": "computes a URL",
    # BedrockEndpointRestClientIo::createControl(), which the scan follows
    "RestClientIo::getConnectionManager": "returns the connection manager",
    "RestClientIo::getTlsOptionsForUrl": "computes TLS options",
    "RestClient::rest_tls_options_for_url": "computes TLS options",
    "HttpRedirectFollower::isSameOrigin": "compares the origins of two URLs",
    "RestConnection::selectEndpointUrl": "checks and returns a URL; its exceptions name the option and not the URL",
    "RestClientIo::getCredentialTlsOptions": "returns the TLS options of a credential exchange",
    "UnstructuredRestClientBase::normalizeTransportUrl": "rewrites the scheme of a URL",
    # functions and objects
    "ds_process_opts": "computes options",
    "ds_get_ds_accept_enc_header": "computes a header",
    "parse_url": "parses a URL",
    "new AsyncJobPoller": "creates a poller, which makes no request in its constructor (its callbacks run later, "
    "through the request methods of the client)",
    "new AutoWriteLock": "takes a lock",
}
# a constructor body whose first statement masks every exception that leaves it with the URL path mask of the client,
# which the client has from the RestClientIo constructor (url_path_mask_source): its calls are not checked.
# Accepts the direct maskDiagnosticException($1) form and the MaskingLoggerWrapper::maskHandledException($1, ...)
# wrapper form (qore#9668); both require assigning the masked hash as the first statement of on_error and rethrowing
# the masked hash's fields (never plain rethrow or $1's fields).
MASKED_BODY_RE = re.compile(
    r"\s*on_error\s*\{\s*(?:\*?\s*hash(?:<[^>]+>)?\s+)?(\w+)\s*=\s*maskDiagnosticException\s*\(\s*\$1\s*\)\s*;"
    r"\s*if\s*\(\s*(?:exists\s+)?\1\s*\)\s*\{\s*(?:set_masked_chain\s*\(\s*\1\.next\s*\)\s*;\s*)?"
    r"rethrow\s+\1\.err\s*,\s*\1\.desc(?:\s*,\s*\1\.arg)?\s*;\s*\}\s*\}"
)
MASKED_HANDLED_BODY_RE = re.compile(
    r"\s*on_error\s*\{\s*\*hash<auto>\s+(\w+)\s*=\s*(?:MaskingLoggerWrapper::)?maskHandledException\s*\(\s*\$1\s*,"
    r"\s*auto\s+sub\s*\(\s*hash<ExceptionInfo>\s+(\w+)\s*\)\s*\{\s*return\s+maskDiagnosticException\s*\(\s*\2\s*\)\s*;"
    r"\s*\}\s*\)\s*;\s*if\s*\(\s*exists\s+\1\s*\)\s*\{\s*(?:set_masked_chain\s*\(\s*\1\.next\s*\)\s*;\s*)?"
    r"rethrow\s+\1\.err\s*,\s*\1\.desc\s*,\s*\1\.arg\s*;\s*\}\s*\}"
)


def body_masks_exceptions(body):
    """Returns True if a constructor body starts with a recognized on_error masking block."""
    inner = body.lstrip("{")
    return bool(MASKED_BODY_RE.match(inner) or MASKED_HANDLED_BODY_RE.match(inner))
# a call of a method of another object that makes a request
OTHER_REQUEST_RE = re.compile(r"\.\s*(\w*[Rr]equest\w*|rest[A-Z]\w*|connect|checkLogin|login\w*|send\w*)\s*\(")
# a call of a function, of a static method or of a method of the object itself, or an object creation
CALL_RE = re.compile(r"(?<![\w.])(self\s*\.\s*)?(new\s+)?((?:[A-Za-z_]\w*::)*)([A-Za-z_]\w*)\s*\(")
NOT_CALLS = {"if", "while", "for", "foreach", "switch", "return", "in", "string", "int", "bool", "sub", "inlist",
             "sprintf", "replace", "exists", "elements", "keys", "remove", "delete", "cast", "catch"}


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


def class_tree(files):
    """Returns the parents of each class and the methods that each class defines"""
    parents = {}
    defined = {}
    for path in files:
        result = scan(path)
        for name, ps in result[0].items():
            parents.setdefault(name, set()).update(ps)
        for cls, method, _line, _body in result[2]:
            defined.setdefault(cls, set()).add(method)
    return parents, defined


def rest_client_io_classes(files):
    """Returns the names of the classes derived from RestClientIo"""
    parents = class_tree(files)[0]

    def derives(name, seen=()):
        if name == "RestClientIo":
            return True
        if name in seen:
            return False
        return any(derives(p, seen + (name,)) for p in parents.get(name, ()))

    return {n for n in parents if n != "RestClientIo" and derives(n)}


def defining_class(cls, method, parents, defined, seen=()):
    """Returns the class that defines the method that a call of a method of the class given runs, if any"""
    if method in defined.get(cls, ()):
        return cls
    for p in sorted(parents.get(cls, ())):
        if p not in seen:
            rv = defining_class(p, method, parents, defined, seen + (cls,))
            if rv:
                return rv
    return None


def resolve_call(m, cls, parents, defined):
    """Returns the key of a call that CALL_RE matched in a method of the class given: "new Class" for an object
    creation, "Class::method" for a method that a class of the qlib sources defines, and the name otherwise (a function)
    """
    qual = m.group(3).rstrip(":").split("::")[-1] if m.group(3) else None
    name = m.group(4)
    if m.group(2):
        return "new " + name
    if not qual and not m.group(1) and name[0].isupper() and name not in defined.get(cls, ()):
        # a declaration with arguments, which the scan turns into a creation
        return "new " + name
    owner = defining_class(qual or cls, name, parents, defined)
    if owner:
        return owner + "::" + name
    return (qual + "::" + name) if qual else name


def ancestors(cls, parents, seen=()):
    """Returns a class and the classes that it inherits, directly or not"""
    rv = {cls}
    for p in parents.get(cls, ()):
        if p not in seen:
            rv |= ancestors(p, parents, seen + (cls,))
    return rv


def param_names(header, method):
    """Returns the names of the parameters of a method from its header"""
    i = header.rfind(method + "(")
    if i < 0:
        return []
    rv = []
    for p in call_args(header, i + len(method)):
        m = re.search(r"(\w+)\s*(?:=.*)?$", p, re.S)
        rv.append(m.group(1) if m else "")
    return rv


def find_constructor_requests(files, root=QLIB, allowed=None, used=None):
    """Returns the calls in the constructor bodies of the subclasses of RestClientIo that may make a request without
    constructorLogin(): every call must be listed in CONSTRUCTOR_CALLS by the class that defines the method that it
    runs, so that a method of a subclass with the name of a listed method is not taken for it; a call of another
    method of the class or of a class that it inherits is followed into the body of every method with that name (each
    overload), whose calls are checked in the same way; a client (RestClientIo or a class derived from it) may be
    created only with options that have url_path_mask_source at that point of the body: a hash literal that sets it,
    a variable that it is set in, or a parameter whose argument has it in every call that the scan follows"""
    allowed = CONSTRUCTOR_CALLS if allowed is None else allowed
    classes = rest_client_io_classes(files)
    clients = classes | {"RestClientIo"}
    parents, defined = class_tree(files)
    # "Class::method" -> [(parameter names, body), ...], one for each overload
    bodies = {}
    for path in files:
        lines = scan(path)[3]
        for cls, method, line, body in scan(path)[2]:
            if not method:
                continue
            header = method_text(lines, line, body, method)[0]
            bodies.setdefault(f"{cls}::{method}", []).append((param_names(header, method), body))

    def calls_of(cls, body, masked, seen):
        """Returns the calls that a body makes and that are not allowed, following the methods of the hierarchy;
        masked are the parameters whose arguments have url_path_mask_source"""
        # a declaration with constructor arguments creates an object of its type
        body = re.sub(r"\b([A-Z][\w:]*)(?:<[^>;]*>)?\s+[a-z_]\w*\s*\(", r"new \1(", strip_closures(body))
        scope = Scope(cls, {}, parents, defined)
        scope.masked = set(masked)
        rv = set()
        for st in body.split(";"):
            for m in CALL_RE.finditer(st):
                if m.group(4) in NOT_CALLS:
                    continue
                key = resolve_call(m, cls, parents, defined)
                args = call_args(st, m.end() - 1)
                if key.startswith("new ") and key[4:] in clients:
                    if not args or not scope.has_option(args[0]):
                        rv.add(key + "(options without url_path_mask_source)")
                    continue
                if key in allowed:
                    if used is not None:
                        used.add(key)
                    continue
                owner = key.split("::")[0]
                if "::" in key and owner in ancestors(cls, parents) and key in bodies and owner != "RestClientIo":
                    for i, (params, callee) in enumerate(bodies[key]):
                        callee_masked = frozenset(p for p, a in zip(params, args) if p and scope.has_option(a))
                        if (key, i, callee_masked) not in seen:
                            seen.add((key, i, callee_masked))
                            rv |= {key + " -> " + c for c in calls_of(cls, callee, callee_masked, seen)}
                    continue
                rv.add(key + "()")
            rv |= {"." + m.group(1) + "()" for m in OTHER_REQUEST_RE.finditer(st)}
            scope.update(st)
        return rv

    found = []
    for path in files:
        rel = path.relative_to(root).as_posix()
        for cls, method, line, body in scan(path)[2]:
            if cls not in classes or method != "constructor":
                continue
            if body_masks_exceptions(body):
                continue
            for call in sorted(calls_of(cls, body, frozenset(), set())):
                found.append(f"qlib/{rel}:{line}: {cls}::constructor(): {call}")
    return found


_scans = {}


def balanced_end(src, i):
    """Returns the index after the parenthesis that closes the one at i"""
    depth = 0
    while i < len(src):
        if src[i] == "(":
            depth += 1
        elif src[i] == ")":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return i


def bracket_base_arguments(src):
    """Returns a stripped source in which the braces of the arguments of the base class constructors in the headers of
    constructors (such as a hash literal: ``: RestClientIo(opts + {"data": "json"}, mgr) {``) are brackets, so that
    the scan takes the brace that follows the arguments, not one in them, as the start of the constructor body"""
    out = list(src)
    for m in re.finditer(r"\bconstructor\s*\(", src):
        i = balanced_end(src, m.end() - 1)
        while i < len(src) and src[i].isspace():
            i += 1
        if i >= len(src) or src[i] != ":" or src.startswith("::", i):
            continue
        depth = 0
        while i < len(src):
            c = src[i]
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            elif c in "{}" and depth == 0:
                break
            elif c == "{":
                out[i] = "["
            elif c == "}":
                out[i] = "]"
            i += 1
    return "".join(out)


def scan(path):
    """Returns lent.scan() of a stripped source in which the url_path_mask_source option is a token and the base class
    constructor arguments have no braces (bracket_base_arguments()), and its lines"""
    if path not in _scans:
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d) / path.name
            src = path.read_text(errors="replace")
            src = re.sub(r"[\"']url_path_mask_source[\"']", OPTION_TOKEN, src)
            src = re.sub(r"\.url_path_mask_source\b", "." + OPTION_TOKEN, src)
            src = NO_SOURCE_RE.sub(NO_SOURCE_TOKEN, src)
            src = bracket_base_arguments(strip_code(src))
            tmp.write_text(src)
            _scans[path] = lent.scan(tmp) + (src.split("\n"),)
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


KEYWORDS = {"if", "while", "for", "foreach", "switch", "return", "case", "else", "on_error", "on_exit", "try",
            "catch", "throw", "rethrow", "new", "cast", "do", "in", "sub"}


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


def split_operands(expr):
    """Returns the top-level operands of an expression with the operator before each one ("+" for the first):
    [(op, operand), ...], split at the top-level + and - operators"""
    rv = []
    depth = 0
    cur = ""
    op = "+"
    for i, c in enumerate(expr):
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c in "+-" and depth == 0 and expr[i + 1:i + 2] not in ("=", c) and expr[i - 1:i] not in ("+", "-") \
                and cur.strip():
            rv.append((op, cur.strip()))
            cur = ""
            op = c
            continue
        cur += c
    if cur.strip():
        rv.append((op, cur.strip()))
    return rv


def sets_option(operand, token=OPTION_TOKEN):
    """Returns True if an operand is a hash literal (or a parenthesized expression, such as a conditional one) that
    sets the option (or, with NO_SOURCE_TOKEN, sets it to no source) at its top level; a hash literal in the
    arguments of a base class constructor has brackets (bracket_base_arguments())"""
    if operand.startswith("{") or operand.startswith("["):
        depth = 0
        for m in re.finditer(r"[{}()\[\]]|" + token + r"\s*:", operand):
            t = m.group(0)
            if t in "{([":
                depth += 1
            elif t in "})]":
                depth -= 1
            elif depth == 1:
                return True
        return False
    return operand.startswith("(") and re.search(token + r"\s*:", operand) is not None


def expr_masked(expr, masked_vars, masked_calls):
    """Returns True if the value of an expression has the option: one of its top-level operands added with + is a
    variable that has the option, a hash literal that sets it or a call of a method that returns options with it, and
    no later operand removes the option with - or sets it to no source with +"""
    rv = False
    for op, operand in split_operands(expr):
        if op == "-":
            if OPTION_TOKEN in operand:
                rv = False
            continue
        if operand in masked_vars or sets_option(operand):
            rv = True
            continue
        if sets_option(operand, NO_SOURCE_TOKEN):
            rv = False
            continue
        m = re.fullmatch(r"(?:self\s*\.\s*)?((?:\w+::)*)(\w+)\s*\(.*\)", operand, re.S)
        if m and masked_calls(m.group(1), m.group(2)):
            rv = True
    return rv


# an object creation in a statement: new, a declaration with arguments, create_object() or a create...Client()
# factory; the opening parenthesis of its arguments ends the match
CREATION_RE = re.compile(r"\bnew\s+([A-Za-z_][\w:]*)(?:<[^>;]*>)?\s*\(|^\s*([A-Z][\w:]*)(?:<[^>;]*>)?\s+[a-z_]\w*\s*\("
                         r"|\b(create_object|create\w*Client)\s*\(", re.M)
# the change of a variable that removes the option from it
REMOVE_RE = re.compile(r"\b(?:remove|delete)\s+(\w+)\s*\.\s*" + OPTION_TOKEN + r"\b|\b(\w+)\s*-=[^;]*" + OPTION_TOKEN)
# a call of a method of the object itself or of a static method: (self., Class::, name)
OWN_CALL_RE = re.compile(r"(?<![\w.])(self\s*\.\s*)?((?:[A-Za-z_]\w*::)*)([A-Za-z_]\w*)\s*\(")


class Scope:
    """The variables of a method that hold values derived from another client, and those that hold options with the
    mechanism, statement by statement"""

    def __init__(self, cls, helpers, parents, defined):
        self.cls = cls
        self.helpers = helpers
        self.parents = parents
        self.defined = defined
        self.tainted = set()
        self.masked = set()
        self.helper_names = {name for _cls, name in helpers}

    def helper(self, qual, name):
        """Returns the kind of the method that a call runs ("derived" or "masked"), if it returns derived options"""
        owner = defining_class(qual.rstrip(":").split("::")[-1] if qual else self.cls, name, self.parents,
                               self.defined)
        return self.helpers.get((owner, name)) if owner else None

    def derived(self, text):
        """Returns True if a text uses the options, URL or manager of another object, or a value derived from them"""
        if (DERIVE_RE.search(text) or URL_RE.search(text)) and not COPY_RE.search(text):
            return True
        if any(re.search(r"\b" + v + r"\b", text) for v in self.tainted):
            return True
        return any(m.group(3) in self.helper_names and self.helper(m.group(2), m.group(3))
                   for m in OWN_CALL_RE.finditer(text))

    def has_option(self, expr):
        return expr_masked(expr, self.masked, lambda q, n: self.helper(q, n) == "masked")

    def update(self, st):
        """Applies the assignments of a statement to the variables"""
        for m in REMOVE_RE.finditer(st):
            self.masked.discard(m.group(1) or m.group(2))
        for m in re.finditer(r"(\w+)\s*\.\s*" + OPTION_TOKEN + r"\s*=(?!=)", st):
            self.masked.add(m.group(1))
        for m in re.finditer(r"(\w+)\s*\.\s*" + NO_SOURCE_TOKEN + r"\s*=(?!=)", st):
            self.masked.discard(m.group(1))
        v = assigned_var(st, False)
        if not v:
            return
        m = re.search(r"\b" + v + r"\s*(\+?)=(?!=)(.*)$", st, re.S)
        if not m:
            return
        rhs = m.group(2)
        # a copy made with copyWithUrl() has the mask of the client
        if self.derived(rhs) and not COPY_RE.search(rhs):
            self.tainted.add(v)
        elif not m.group(1):
            self.tainted.discard(v)
        if m.group(1):
            if self.has_option(rhs):
                self.masked.add(v)
            elif any(op == "+" and sets_option(o, NO_SOURCE_TOKEN) for op, o in split_operands(rhs)):
                self.masked.discard(v)
        elif self.has_option(rhs):
            self.masked.add(v)
        else:
            self.masked.discard(v)
        if REMOVE_RE.search(st) or re.search(r"-\s*" + OPTION_TOKEN, rhs):
            self.masked.discard(v)


def creations(st):
    """Returns the creations of a statement: [(class name or None, arguments), ...]"""
    rv = []
    for m in CREATION_RE.finditer(st):
        name = m.group(1) or m.group(2)
        rv.append((name.split("::")[-1] if name else None, call_args(st, m.end() - 1)))
    return rv


def method_statements(files):
    """Yields (file, class, method, line, statements) for each method"""
    for path in files:
        result = scan(path)
        lines = result[3]
        for cls, method, line, body in result[2]:
            yield path, cls, method, line, method_text(lines, line, body, method or "")[1].split(";")


def deriving_helpers(files, parents, defined):
    """Returns the methods that return options, a URL or a manager derived from another object, by (class, method):
    "masked" if what they return has the option, otherwise "derived"; a method that creates the object that it
    returns is a creation site itself"""
    helpers = {}
    # the methods that can derive: those that use another object's options, URL or manager, then those that call a
    # method found so far
    # a block that the scan takes for a method has the name of its keyword
    methods = [m for m in method_statements(files) if m[2] not in (None, "constructor") and m[2] not in KEYWORDS
               and "return" in ";".join(m[4])]
    pattern = re.compile(DERIVE_RE.pattern + "|" + URL_RE.pattern)
    while True:
        changed = False
        for _path, cls, method, _line, stmts in methods:
            if (cls, method) in helpers or not pattern.search(";".join(stmts)):
                continue
            scope = Scope(cls, helpers, parents, defined)
            for st in stmts:
                m = re.search(r"\breturn\b(.*)$", st, re.S)
                if m and not CREATION_RE.search(m.group(1)) and scope.derived(m.group(1)):
                    helpers[(cls, method)] = "masked" if scope.has_option(m.group(1)) else "derived"
                    changed = True
                    break
                scope.update(st)
        if not changed:
            return helpers
        names = sorted({name for _cls, name in helpers})
        pattern = re.compile(DERIVE_RE.pattern + "|" + URL_RE.pattern + r"|\b(?:" + "|".join(names) + r")\s*\(")


def find_unmasked(files, root=QLIB, allowed=ALLOWED):
    """Returns the derivation sites without the mechanism, and the entries of the allowed list that are not found

    Every object that a method creates (with new, a declaration, create_object() or a create...Client() factory) from
    the options, the URL or the manager of another object, directly, through a variable assigned from them or through
    a method that returns them, must be masked: an argument of the creation is a variable that has the option at that
    point of the method (the option is set in it and not removed), a hash literal that sets the option or a call of a
    method that returns options with it; or the class of the object sets the option in its constructor (with the
    source argument given, for a class that sets it only when a source is given); or the object is created in a
    variable that inheritUrlPathMaskFrom() is called on.
    """
    inheriting = inheriting_classes(files)
    parents, defined = class_tree(files)
    helpers = deriving_helpers(files, parents, defined)
    found = []
    seen = set()
    names = sorted({name for _cls, name in helpers})
    pattern = re.compile(DERIVE_RE.pattern + "|" + URL_RE.pattern
                         + (r"|\b(?:" + "|".join(names) + r")\s*\(" if names else ""))
    for path, cls, method, line, stmts in method_statements(files):
        rel = path.relative_to(root).as_posix()
        text = ";".join(stmts)
        # a method that creates nothing or derives nothing has no site
        if not CREATION_RE.search(text) or not pattern.search(text):
            continue
        inherited_vars = set(re.findall(r"(\w+)\s*\.\s*inheritUrlPathMaskFrom\s*\(", text))
        scope = Scope(cls, helpers, parents, defined)
        unmasked = False
        for st in stmts:
            target = assigned_var(st, True)
            for name, args in creations(st):
                if name in NO_CLIENTS:
                    continue
                if not any(scope.derived(a) for a in args) or COPY_RE.search(st):
                    continue
                if any(scope.has_option(a) for a in args):
                    continue
                if name in inheriting and len(args) > inheriting[name]:
                    continue
                if target and target in inherited_vars:
                    continue
                unmasked = True
            scope.update(st)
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
            # with the header, which has the arguments of the base class constructors
            for cls, method, line, body in scan(path)[2]:
                if MECHANISM_RE.search(method_text(scan(path)[3], line, body, method or "")[1]):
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
        used = set()
        self.assertEqual([], find_constructor_requests(files, used=used), "make the request of a constructor with "
                         "constructorLogin(), list a call that makes no request in CONSTRUCTOR_CALLS, or create a "
                         "client with the url_path_mask_source option")
        self.assertEqual([], sorted(set(CONSTRUCTOR_CALLS) - used), "entries of CONSTRUCTOR_CALLS that no "
                         "constructor body calls")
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
public class RestClientIo {
    constructor(hash<auto> opts) {
    }

    setConnectionPath(string path) {
    }

    private final constructorLogin() {
    }

    string getUrl() {
        return "u";
    }
}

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
        string u = getUrl();
    }
}

# a method with the name of a listed method, which the class defines itself
public class YOwnIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        string u = getUrl();
        hash<auto> c = getCredentials(opts);
        parse_url(u);
    }

    string getUrl() {
        return restGet("/x").body;
    }

    hash<auto> getCredentials(hash<auto> opts) {
        return restGet("/c").body;
    }
}

# a hash literal in the arguments of the base class constructor
public class YHashIo inherits RestClientIo {
    constructor(hash<auto> opts, object mgr) : RestClientIo(opts + {"data": "json", "x": {"y": 1}}, mgr) {
        mgr.request("GET");
        checkLogin();
    }
}

# a body whose first statement masks its exceptions
public class YMaskedIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts + {"data": "json"}) {
        on_error {
            *hash<ExceptionInfo> mex = maskDiagnosticException($1);
            if (mex) {
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        checkLogin();
    }
}

# a body whose first statement masks its exceptions via maskHandledException()
public class YMaskedHandledIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts + {"data": "json"}) {
        on_error {
            *hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                return maskDiagnosticException(ex);
            });
            if (exists mex) {
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        checkLogin();
    }
}

# a request before the masking statement
public class YLateIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        checkLogin();
        on_error {
            *hash<ExceptionInfo> mex = maskDiagnosticException($1);
            if (mex) {
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
    }
}

# a request in a method of the class that the constructor calls
public class YFollowIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        setup(opts);
    }

    private:internal setup(hash<auto> opts) {
        hash<auto> o = opts;
        mgr.request("GET");
    }
}

public class YNotRest {
    constructor() {
        checkLogin();
    }
}
""")
            files = qlib_sources(root)
            self.assertEqual(["qlib/Y.qc:18: YClientIo::constructor(): checkLogin()",
                              "qlib/Y.qc:25: YOtherIo::constructor(): .request()",
                              "qlib/Y.qc:25: YOtherIo::constructor(): new YReq()",
                              "qlib/Y.qc:35: YOwnIo::constructor(): YOwnIo::getCredentials -> restGet()",
                              "qlib/Y.qc:35: YOwnIo::constructor(): YOwnIo::getUrl -> restGet()",
                              "qlib/Y.qc:52: YHashIo::constructor(): .request()",
                              "qlib/Y.qc:52: YHashIo::constructor(): checkLogin()",
                              "qlib/Y.qc:89: YLateIo::constructor(): checkLogin()",
                              "qlib/Y.qc:89: YLateIo::constructor(): maskDiagnosticException()",
                              "qlib/Y.qc:102: YFollowIo::constructor(): YFollowIo::setup -> .request()"],
                             find_constructor_requests(files, root))

    def test_detects_weak_masked_body(self):
        # negative probes: weakened on_error / try-catch forms that do not mask every leaving exception must still
        # be reported
        m_handled = (
            "*hash<auto> mex = MaskingLoggerWrapper::maskHandledException($1, "
            "auto sub (hash<ExceptionInfo> ex) { return maskDiagnosticException(ex); });"
        )
        g_rethrow = "if (exists mex) { rethrow mex.err, mex.desc, mex.arg; }"
        probes = {
            "on_error not first": f"checkLogin(); on_error {{ {m_handled} {g_rethrow} }}",
            "plain rethrow": "on_error { hash<auto> m = maskDiagnosticException($1); rethrow; } checkLogin();",
            "plain rethrow in if": "on_error { hash<auto> m = maskDiagnosticException($1); if (m) { rethrow; } } checkLogin();",
            "rethrow $1 fields": "on_error { hash<auto> m = maskDiagnosticException($1); if (m) { rethrow $1.err, $1.desc; } } checkLogin();",
            "handled drops mask": (
                "on_error { *hash<auto> mex = maskHandledException($1, "
                "auto sub (hash<ExceptionInfo> ex) { maskDiagnosticException(ex); return ex; }); "
                f"{g_rethrow} }} checkLogin();"
            ),
            "mask in uncalled sub": (
                "on_error { code c = sub () { hash<auto> m = maskDiagnosticException($1); "
                "rethrow m.err, m.desc; }; } checkLogin();"
            ),
            "mask under condition": (
                "on_error { if (opts.dbg) { hash<auto> m = maskDiagnosticException($1); "
                "rethrow m.err, m.desc; } } checkLogin();"
            ),
            "mask in string": 'on_error { log("maskDiagnosticException($1) rethrow"); } checkLogin();',
            "mask in comment": "on_error { # maskDiagnosticException($1) rethrow\n } checkLogin();",
            "brace in string": 'on_error { log("{"); } checkLogin(); if (a) { maskDiagnosticException($1); rethrow; log("}"); }',
            "brace in regex": 'on_error { if ($1.desc =~ /[{]/) { log("a"); } } checkLogin(); on_error { maskDiagnosticException($1); rethrow; }',
            "request in handler before direct mask": (
                "on_error { checkLogin(); hash<auto> m = maskDiagnosticException($1); "
                "if (m) { rethrow m.err, m.desc, m.arg; } } int i = 1;"
            ),
            "request in handler before handled mask": f"on_error {{ checkLogin(); {m_handled} {g_rethrow} }} int i = 1;",
            "try catch request in catch": (
                "try { int i = 1; } catch (hash<ExceptionInfo> ex) { checkLogin(); "
                "*hash<auto> m = maskDiagnosticException(ex); rethrow m.err, m.desc; }"
            ),
            "try catch plain rethrow": (
                "try { checkLogin(); } catch (hash<ExceptionInfo> ex) { maskDiagnosticException(ex); rethrow; }"
            ),
            "try catch leading request": (
                "int i = checkLogin(); try { i = 2; } catch (hash<ExceptionInfo> ex) "
                "{ *hash<auto> m = maskDiagnosticException(ex); rethrow m.err; }"
            ),
        }
        for label, body in probes.items():
            with tempfile.TemporaryDirectory() as d:
                f = Path(d) / "Probe.qc"
                f.write_text(
                    "public class RestClientIo { constructor(hash<auto> opts) {} }\n"
                    f"public class ProbeIo inherits RestClientIo {{\n"
                    f"    constructor(hash<auto> opts) : RestClientIo(opts) {{\n"
                    f"        {body}\n"
                    f"    }}\n"
                    f"}}\n"
                )
                self.assertTrue(find_constructor_requests([f], Path(d)), f"probe must be reported: {label}")

    def test_detects_unmasked_constructor_client(self):
        # a fail-first check of the client creations of the constructor scan, and of the overloads that it follows
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "Z.qc").write_text("""
public class RestClientIo {
    constructor(hash<auto> opts) {
    }
}

public class ZClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
    }
}

# the option is given to the method that creates the client, which keeps it
public class ZGoodIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url": "u", "url_path_mask_source": self});
    }

    private:internal createControl(hash<auto> control_opts) {
        ZClientIo a(control_opts + {"x": 1});
        control = new ZClientIo(control_opts);
    }
}

# the method that creates the client is not given the option
public class ZBadIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url": "u"});
    }

    private:internal createControl(hash<auto> control_opts) {
        control = new ZClientIo(control_opts);
    }
}

# a client created with other options than those with the option
public class ZLeakIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url_path_mask_source": self});
    }

    private:internal createControl(hash<auto> control_opts) {
        control = new ZClientIo(control_opts);
        ZClientIo leak({"url": control_opts.url});
    }
}

# a client created after the option is removed
public class ZRemovedIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url_path_mask_source": self});
    }

    private:internal createControl(hash<auto> control_opts) {
        remove control_opts.url_path_mask_source;
        control = new ZClientIo(control_opts);
    }
}

# clients created in the constructor body itself
public class ZDirectIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        hash<auto> o = opts;
        o.url_path_mask_source = self;
        ZClientIo a(o);
        RestClientIo b(opts + {"url_path_mask_source": self});
        RestClientIo c(opts);
    }
}

# every overload of a method that a constructor calls is followed, not only the first one
public class ZOverloadIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        setup(opts);
    }

    private:internal setup(int x) {
    }

    private:internal setup(hash<auto> opts) {
        mgr.request("GET");
    }
}
""")
            files = qlib_sources(root)
            # a listed creation of a client is not allowed without the option
            listed = {"new ZClientIo": "a client", "new RestClientIo": "a client"}
            self.assertEqual(["qlib/Z.qc:26: ZBadIo::constructor(): ZBadIo::createControl -> "
                              "new ZClientIo(options without url_path_mask_source)",
                              "qlib/Z.qc:37: ZLeakIo::constructor(): ZLeakIo::createControl -> "
                              "new ZClientIo(options without url_path_mask_source)",
                              "qlib/Z.qc:49: ZRemovedIo::constructor(): ZRemovedIo::createControl -> "
                              "new ZClientIo(options without url_path_mask_source)",
                              "qlib/Z.qc:61: ZDirectIo::constructor(): "
                              "new RestClientIo(options without url_path_mask_source)",
                              "qlib/Z.qc:72: ZOverloadIo::constructor(): ZOverloadIo::setup -> .request()"],
                             find_constructor_requests(files, root, allowed=listed))

    def test_detects_no_source_option(self):
        # a fail-first check of the option set to no source (NOTHING), which gives no mask
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "N.qc").write_text("""
public class RestClientIo {
    constructor(hash<auto> opts) {
    }
}

public class NClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
    }
}

# a class whose constructor sets the option to no source does not mask
public class NNoSource inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts + {"url_path_mask_source": NOTHING}) {
    }
}

public class NProvider {
    static NClientIo badLiteral(NClientIo rest) {
        return new NClientIo(rest.getConstructorOptions() + {"url_path_mask_source": NOTHING});
    }

    static NClientIo badAdded(NClientIo rest) {
        return new NClientIo(rest.getConstructorOptions() + {"url_path_mask_source": rest}
            + {"url_path_mask_source": NOTHING});
    }

    static NClientIo badSet(NClientIo rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        opts.url_path_mask_source = NOTHING;
        return new NClientIo(opts);
    }

    static NClientIo badAssignAdd(NClientIo rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        opts += {"url_path_mask_source": NOTHING};
        return new NClientIo(opts);
    }

    static NNoSource badClass(NClientIo rest) {
        return new NNoSource(rest.getConstructorOptions());
    }

    static NClientIo good(NClientIo rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": NOTHING};
        opts.url_path_mask_source = rest;
        return new NClientIo(opts);
    }
}

# the same in the constructor scan
public class NCtorIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url_path_mask_source": self});
    }

    private:internal createControl(hash<auto> control_opts) {
        NClientIo c(control_opts);
        NClientIo a(control_opts + {"url_path_mask_source": NOTHING});
    }
}

public class NCtorSetIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url_path_mask_source": self});
    }

    private:internal createControl(hash<auto> control_opts) {
        NClientIo c(control_opts);
        hash<auto> o = control_opts;
        o.url_path_mask_source = NOTHING;
        NClientIo b(o);
    }
}

public class NCtorNothingIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
        createControl(opts + {"url_path_mask_source": NOTHING});
    }

    private:internal createControl(hash<auto> control_opts) {
        NClientIo c(control_opts);
    }
}
""")
            files = qlib_sources(root)
            found, stale = find_unmasked(files, root, {})
            self.assertEqual(["qlib/N.qc:19: NProvider::badLiteral()", "qlib/N.qc:23: NProvider::badAdded()",
                              "qlib/N.qc:28: NProvider::badSet()", "qlib/N.qc:34: NProvider::badAssignAdd()",
                              "qlib/N.qc:40: NProvider::badClass()"], found)
            self.assertEqual([], stale)
            self.assertNotIn("NNoSource", inheriting_classes(files))
            self.assertEqual(["qlib/N.qc:53: NCtorIo::constructor(): NCtorIo::createControl -> "
                              "new NClientIo(options without url_path_mask_source)",
                              "qlib/N.qc:64: NCtorSetIo::constructor(): NCtorSetIo::createControl -> "
                              "new NClientIo(options without url_path_mask_source)",
                              "qlib/N.qc:77: NCtorNothingIo::constructor(): NCtorNothingIo::createControl -> "
                              "new NClientIo(options without url_path_mask_source)"],
                             find_constructor_requests(files, root, allowed={}))

    def test_detects_parenthesized_no_source_option(self):
        # a fail-first check of the option set to NOTHING in parentheses, which is no source either; the option set
        # to a variable is a source to a static scan, whatever its value (the documented limit)
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "P.qc").write_text("""
public class RestClientIo {
    constructor(hash<auto> opts) {
    }
}

public class PClientIo inherits RestClientIo {
    constructor(hash<auto> opts) : RestClientIo(opts) {
    }
}

public class PProvider {
    static PClientIo badLiteral(PClientIo rest) {
        return new PClientIo(rest.getConstructorOptions() + {"url_path_mask_source": (NOTHING)});
    }

    static PClientIo badSet(PClientIo rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        opts.url_path_mask_source = ( (NOTHING) );
        return new PClientIo(opts);
    }

    static PClientIo variable(PClientIo rest, *PClientIo src) {
        return new PClientIo(rest.getConstructorOptions() + {"url_path_mask_source": src});
    }
}
""")
            files = qlib_sources(root)
            found, stale = find_unmasked(files, root, {})
            self.assertEqual(["qlib/P.qc:13: PProvider::badLiteral()", "qlib/P.qc:17: PProvider::badSet()"], found)
            self.assertEqual([], stale)

    def test_mask_not_given_out(self):
        # no method copies the mask to another object, and the getter of RestClientIo is private:internal
        for path in qlib_sources():
            src = strip_code(path.read_text(errors="replace"))
            self.assertFalse("copyUrlPathMaskTo" in src, str(path))
        src = strip_code((QLIB / "RestClientIo.qm").read_text())
        self.assertRegex(src, r"private:internal \*code<string\(string\)> getUrlPathMask\(\)")
        self.assertRegex(src, r"final inheritUrlPathMaskFrom\(object source\)")
        # the methods of the connection manager to which a client gives its mask, on a manager that the code that
        # creates the client can choose, are final, so that a subclass of the manager does not get the mask
        src = strip_code((QLIB / "HttpClientIo/HttpClientConnectionManager.qc").read_text())
        for decl in ("final string addLogMask(code<string(string)> mask)", "final string copyLogMask(string id)",
                     "final bool removeLogMask(string id)"):
            self.assertIn(decl, src)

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

    # options that a method returns are derived as they are in the method
    private hash<auto> derivedOpts(XClient rest) {
        return rest.getConstructorOptions();
    }

    XClientIo badHelper(XClient rest) {
        return new XClientIo(derivedOpts(rest));
    }

    private hash<auto> maskedOpts(XClient rest) {
        return rest.getConstructorOptions() + {"url_path_mask_source": rest};
    }

    XClientIo goodHelper(XClient rest) {
        return new XClientIo(self.maskedOpts(rest));
    }

    # a variable with the option that only appears in the arguments does not give the option
    list<XClientIo> badAppears(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        XClientIo a(opts);
        hash<auto> opts2 = rest.getConstructorOptions();
        XClientIo b(opts2 + {"x": opts});
        return (a, b);
    }

    # an option that is removed before the creation is not given
    XClientIo badRemoved(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        remove opts.url_path_mask_source;
        return new XClientIo(opts);
    }

    XClientIo badSubtracted(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions() + {"url_path_mask_source": rest};
        return new XClientIo(opts - "url_path_mask_source");
    }

    XClientIo goodSet(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions();
        opts.url_path_mask_source = rest;
        return new XClientIo(opts);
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
                              "qlib/X.qc:43: XProvider::badSecond()", "qlib/X.qc:50: XProvider::badCond()",
                              "qlib/X.qc:63: XProvider::badHelper()", "qlib/X.qc:76: XProvider::badAppears()",
                              "qlib/X.qc:85: XProvider::badRemoved()", "qlib/X.qc:91: XProvider::badSubtracted()"],
                             found)
            self.assertEqual([], stale)
            # an allowed entry that is not found is reported
            self.assertEqual([("X.qc", "XProvider", "gone")],
                             find_unmasked(files, root, {("X.qc", "XProvider", "gone"): "reason"})[1])


if __name__ == "__main__":
    unittest.main()
