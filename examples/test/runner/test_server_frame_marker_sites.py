#!/usr/bin/env python3
"""Only the handler frames of the HTTP server modules enter a server frame (qore#9079).

A ServerFrameMarker attests code identity: ServerFrameMarker::enter() accepts only an immediate caller that is library
code of a server module, whatever code that module code serves (see design/http-server-handler-context-boundary.md).
The marker therefore means "the server's code entered a frame around a handler's code" only as long as the server
modules call enter() in their handler frames alone: a closure or a call reference of a server module that calls it
could be handed to other code, and a method outside the frames could enter a frame around code that is not a
handler's.  This test pins the calls of enter() in qlib to the 9 calls in the 9 frame methods:

|!Source|!Class|!Method|!Calls
|qlib/HttpServer.qm|HttpServer|dispatchHandlerRequest|1 (the request)
|qlib/HttpServer.qm|HttpServer|handleRoutedRequest|1 (the reply)
|qlib/HttpServer.qm|ResponseAfterSendNotifier|call|1 (the after_send callback)
|qlib/HttpServer.qm|UpgradeHandoffGuard|fire|1 (the notification of an abandoned protocol upgrade)
|qlib/WebSocketHandler.qm|WebSocketStreamProcessor|processFrames|1 (HTTP/2 and HTTP/3 WebSocket messages)
|qlib/WebSocketHandler.qm|WebSocketStreamProcessor|callGotRawMessageControl|1 (HTTP/2 and HTTP/3 control frames)
|qlib/WebSocketHandler.qm|WebSocketHandler|endAsyncConnection|1 (the end of a connection)
|qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc|HttpWebSocketPollOperation|processServerFrame|1 (HTTP/1.1 WebSocket messages)
|qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc|HttpWebSocketPollOperation|callGotRawMessageControl|1 (HTTP/1.1 control)

It fails on a call of enter() anywhere else, also on one inside a closure in a frame method, on a call reference to
enter(), and on a dynamic reference to the class (a string that names ServerFrameMarker, as call_static_method() and
similar take) that could reach enter() without naming it in code.  A frame method can also be reached through a
closure that calls it or a call reference to it (the HttpServer and WebSocket frame methods are private:internal, so no
other class can call them directly; HttpServer::handleRequest() is private and delegates to the private:internal
handleRoutedRequest()/dispatchHandlerRequest() methods after splitting for qore#9336, so its references and closures are
pinned via FRAME_ENTRIES); the references in the server modules' sources are pinned in ALLOWED_REFERENCES, each of which
is handed
only to the async I/O controller or kept in a private member, and a new one fails.  In the sources of the server
modules a dynamic call of a static method (call_static_method(), call_static_method_args(),
Program::callStaticMethod()) and a class lookup by a name that is not a string literal (Class::forName()) fail, as a
name built at run time (for example by concatenation) is not visible to the check; only the calls of
SandboxManager::createTrustedBuildCall(), createSystemThreadCall() and createSystemPolicyCall() by string literals pass
(LITERAL_CALLS): each takes a closure, whose code is scanned as well.  Comments are not code and are
skipped, as are the contents of strings and of regular expression literals; what this test covers is the Qore source
in qlib (the test suite calls enter() on purpose, to check that its markers never pass).
qlib/HttpServerUtil.qm, which defines the class, is scanned like any other source: it is not one of
ServerFrameMarker::ServerModules, but a call of enter() in its code that a server module calls has that module as its
immediate caller (calls within one Program are not frames), so it must not call enter() either; the test checks that
the list names exactly the four server modules.

The handler's own bracket is pinned too, so that no server code runs a handler's code around a save that has no
marker: in the sources that call them (the server modules and qlib/HttpServerUtil.qm), saveThreadLocalData() is called
only by ServerFrameMarker::enter() and by the default AbstractHttpRequestHandler::saveThreadLocalData(ServerFrameMarker),
which calls the variant without a marker; restoreThreadLocalData() is called only with the marker of the frame
(tld_marker) in a frame method, once for each of its calls of enter(), and by the default
AbstractHttpRequestHandler::restoreThreadLocalData(ServerFrameMarker, *hash<auto>).  A frame method of
qlib/HttpServer.qm can also restore with HandlerCalls::restoreData(), which does nothing for a handler that is gone:
that method has the only other call of restoreThreadLocalData(), and is itself called only with the marker of the frame
in a frame method.  A call reference to any of them fails.
A call by name (a string literal that is the method's name, as call_object_method() takes) is allowed only in
HttpWebSocketPollOperation::processServerFrame() and HttpWebSocketPollOperation::callGotRawMessageControl(), once in
each for each method: the bracket of a handler of another class, which only implements the methods and is called as
before, without a marker; the names are also allowed once each in
ServerFrameMarker::needsFrame(), which looks for the declarations of the methods in a handler's class hierarchy and
calls neither (qore#9323).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from collections import Counter
from functools import lru_cache
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

#! (source relative to the repository, class, method) -> number of calls of enter()
EXPECTED = {
    ("qlib/HttpServer.qm", "HttpServer", "dispatchHandlerRequest"): 1,
    ("qlib/HttpServer.qm", "HttpServer", "handleRoutedRequest"): 1,
    ("qlib/HttpServer.qm", "ResponseAfterSendNotifier", "call"): 1,
    ("qlib/HttpServer.qm", "UpgradeHandoffGuard", "fire"): 1,
    ("qlib/WebSocketHandler.qm", "WebSocketStreamProcessor", "processFrames"): 1,
    ("qlib/WebSocketHandler.qm", "WebSocketStreamProcessor", "callGotRawMessageControl"): 1,
    ("qlib/WebSocketHandler.qm", "WebSocketHandler", "endAsyncConnection"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation", "processServerFrame"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation",
     "callGotRawMessageControl"): 1,
}

#! (source relative to the repository, class, method): entry methods that delegate to frame methods in EXPECTED
#! without calling enter() directly; their call references and closures are pinned in ALLOWED_REFERENCES just like
#! frame methods (qore#9336)
FRAME_ENTRIES = {
    ("qlib/HttpServer.qm", "HttpServer", "handleRequest"),
}

#! (source, frame class, frame method, kind, class of the reference, method of the reference) -> number of references
#! to a frame method or frame entry: a call reference ("reference") or a closure that calls it ("closure"); each is
#! handed only to the async I/O controller, which runs it in the server's own work, or kept in a private member of
#! server code
ALLOWED_REFERENCES = {
    # the listener that the server creates keeps the request method in a private member and calls it for each request
    ("qlib/HttpServer.qm", "HttpServer", "handleRequest", "reference", "HttpServer", "getListener"): 1,
    # the call of the after_send callback, wrapped as work of the module cleanup and run in a new thread
    ("qlib/HttpServer.qm", "ResponseAfterSendNotifier", "call", "closure", "ResponseAfterSendNotifier", "getCall"): 1,
    # a pass over the stream run synchronously as work of the module cleanup
    ("qlib/WebSocketHandler.qm", "WebSocketStreamProcessor", "processFrames", "reference", "WebSocketStreamProcessor",
     "runFrameLoop"): 1,
    # the end of a connection, given only to getAsyncConnectionEnd() (private:internal), whose closure is kept by the
    # poll operation or the stream processor of the connection, or given to the submit callback of the context, and
    # run once when the connection ends; its marker passes only for the connection whose start the server granted with
    # the context (compared deeply with exact types, callbacks by identity).  A reference and not a closure, as the
    # end of the connection must also run after the handler was deleted
    ("qlib/WebSocketHandler.qm", "WebSocketHandler", "endAsyncConnection", "reference", "WebSocketHandler",
     "startImpl"): 2,
    # a frame run synchronously as work of the module cleanup
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation", "processServerFrame",
     "closure", "HttpWebSocketPollOperation", "handlerPoolDrain"): 1,
}

#! the source that defines ServerFrameMarker
DEFINING_SOURCE = "qlib/HttpServerUtil.qm"

#! (source, class, method) -> number of calls of the handler's saveThreadLocalData() allowed there
ALLOWED_SAVES = {
    (DEFINING_SOURCE, "ServerFrameMarker", "enter"): 1,
    (DEFINING_SOURCE, "AbstractHttpRequestHandler", "saveThreadLocalData"): 1,
}

#! (source, class, method) -> number of calls of restoreThreadLocalData() allowed there besides those of the frames
ALLOWED_RESTORES = {
    (DEFINING_SOURCE, "AbstractHttpRequestHandler", "restoreThreadLocalData"): 1,
    # the restore for a handler that can have been deleted; its calls are checked like those of restoreThreadLocalData()
    ("qlib/HttpServer.qm", "HandlerCalls", "restoreData"): 1,
}

#! (source, class, method, bracket method) -> number of calls by name (a string literal) allowed there: the bracket of a
#! handler that is not an AbstractHttpRequestHandler, which has no overload with a marker
ALLOWED_BY_NAME = {
    # not a call: the names that ServerFrameMarker::needsFrame() looks for among the methods that the classes of a
    # handler's hierarchy declare, to decide whether the server enters frames for the handler (qore#9323)
    (DEFINING_SOURCE, "ServerFrameMarker", "needsFrame", "saveThreadLocalData"): 1,
    (DEFINING_SOURCE, "ServerFrameMarker", "needsFrame", "restoreThreadLocalData"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation", "processServerFrame",
     "saveThreadLocalData"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation", "processServerFrame",
     "restoreThreadLocalData"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation",
     "callGotRawMessageControl", "saveThreadLocalData"): 1,
    ("qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc", "HttpWebSocketPollOperation",
     "callGotRawMessageControl", "restoreThreadLocalData"): 1,
}

#! a call (or a call reference) of the handler's bracket methods; group 1: a call reference, group 2: the method
BRACKET_RE = re.compile(r"(\\\s*)?(?:\b\w+\s*(?:::|\.)\s*)*\b(saveThreadLocalData|restoreThreadLocalData|restoreData)"
                        r"\s*\(")
#! the first argument of a restore in a frame: the marker of the frame
FRAME_RESTORE_ARG_RE = re.compile(r"\s*tld_marker\s*,")
#! the first arguments of HandlerCalls::restoreData() in a frame: the handler and the marker of the frame
FRAME_RESTORE_DATA_ARG_RE = re.compile(r"\s*\w+\s*,\s*tld_marker\s*,")

#! the sources of the server modules (ServerFrameMarker::ServerModules), whose code can enter a frame
SERVER_SOURCE_RE = re.compile(r"^qlib/(HttpServer\.qm|WebSocketHandler\.qm|HttpServerAsyncIo/)")

#! dynamic calls of static methods
DYNAMIC_CALL_RE = re.compile(r"\b(call_static_method(?:_args)?|callStaticMethod(?:Args)?)\s*\(")
#! the arguments of a call that names the class and the method with string literals
LITERAL_NAMES_RE = re.compile(r"""\s*(["'])[^"']*\1\s*,\s*(["'])[^"']*\2\s*[,)]""")
#! the static methods that a dynamic call can name with string literals: they call no method by a name that they get
LITERAL_CALLS = {("SandboxManager", "createTrustedBuildCall"), ("SandboxManager", "createSystemThreadCall"),
    ("SandboxManager", "createSystemPolicyCall")}
#! a class lookup by name; its argument must be a string literal
FOR_NAME_RE = re.compile(r"\bforName\s*\(\s*(\S)")

ENTER_RE = re.compile(r"(\\\s*)?(?:\b\w+\s*::\s*)*\bServerFrameMarker\s*::\s*enter\b")
CLASS_RE = re.compile(r"\bclass\s+(\w+)")
CLOSURE_RE = re.compile(r"\bsub\s*\(")
#! the operators that a regular expression literal follows
REGEX_OP_RE = re.compile(r"[=!]~\s*(s|x|tr|)/")
METHOD_RE = re.compile(r"(\w+)\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*(?:\[[^\]]*\])?\s*(?::[^{]*)?$", re.S)


@lru_cache(maxsize=None)
def strip_code(text):
    """Returns (code, strings): the text with comments blanked and string contents blanked, keeping offsets and
    newlines, and the string literals with their offsets."""
    out = []
    strings = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "#":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "=!" and REGEX_OP_RE.match(text, i):
            m = REGEX_OP_RE.match(text, i)
            j = m.end()
            out.append(text[i:j])
            # s/// and tr/// have two parts, the others one
            parts = 2 if m.group(1) in ("s", "tr") else 1
            while parts and j < n:
                k = j
                while k < n and text[k] != "/":
                    k += 2 if text[k] == "\\" else 1
                k = min(k, n)
                out.append(re.sub(r"[^\n]", " ", text[j:k]))
                if k < n:
                    out.append("/")
                    k += 1
                j = k
                parts -= 1
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            strings.append((i, text[i + 1:j - 1]))
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j - 1]) + (c if j <= n and text[j - 1] == c else ""))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out), strings


@lru_cache(maxsize=None)
def find_blocks(code):
    """Returns the blocks of code: (start, end, header), where the header is the code between the previous ; { or }
    and the brace; the braces of a hash literal (one that follows = ( , : [ or return) are blocks too, but they do not
    end the header of the block they are in, as a closure's parameter default does not end its header."""
    stack = []
    blocks = []
    last = 0
    for i, c in enumerate(code):
        if c == "{":
            k = i - 1
            while k >= 0 and code[k].isspace():
                k -= 1
            is_hash = k >= 0 and (code[k] in "=(,:[" or (code[max(0, k - 5):k + 1] == "return"
                                                       and (k < 6 or not (code[k - 6].isalnum() or code[k - 6] == "_"))))
            stack.append((i, code[last:i], is_hash))
            if not is_hash:
                last = i + 1
        elif c == "}":
            if stack:
                start, header, is_hash = stack.pop()
                blocks.append((start, i, header))
                if is_hash:
                    continue
            last = i + 1
        elif c == ";":
            last = i + 1
    return blocks


def locate(blocks, pos):
    """Returns (class, method, closure) of the code at pos: the innermost class, its method, and whether the code is
    in a closure in that method."""
    enclosing = sorted((b for b in blocks if b[0] < pos < b[1]), key=lambda b: b[0])
    cls = method = None
    closure = False
    for k, (start, end, header) in enumerate(enclosing):
        cm = CLASS_RE.search(header)
        if cm:
            cls = cm.group(1)
            method = None
            if k + 1 < len(enclosing):
                mm = METHOD_RE.search(enclosing[k + 1][2].strip())
                method = mm.group(1) if mm else None
            closure = False
        elif CLOSURE_RE.search(header):
            closure = True
    return cls, method, closure


def find_sites(text):
    """Returns the references to ServerFrameMarker::enter() in a source and the dynamic references to the class.

    Each site is a dict: line, cls (the innermost class), method (the method of that class), closure (in a closure),
    reference (a call reference)."""
    code, strings = strip_code(text)
    blocks = find_blocks(code)
    sites = []
    for m in ENTER_RE.finditer(code):
        pos = m.start()
        cls, method, closure = locate(blocks, pos)
        sites.append({
            "line": code.count("\n", 0, pos) + 1,
            "cls": cls,
            "method": method,
            "closure": closure,
            "reference": bool(m.group(1)),
        })
    dynamic = [code.count("\n", 0, pos) + 1 for pos, s in strings if "ServerFrameMarker" in s]
    return sites, dynamic


def find_frame_references(rel, text):
    """Returns the references to the frame methods of a source: a list of (key, line), where the key is that of
    ALLOWED_REFERENCES.  A reference is a call reference to a frame method, or a call of one in a closure; it names
    the method qualified with its class, or unqualified (or with self.) in the code of that class."""
    code, strings = strip_code(text)
    blocks = find_blocks(code)
    refs = []
    for (src, fcls, fmethod) in (*EXPECTED, *FRAME_ENTRIES):
        if src != rel:
            continue
        pat = re.compile(r"(\\\s*)?(?:\b(\w+)\s*::\s*|\bself\s*\.\s*|(?<![\w.>:]))\b%s\s*\(" % re.escape(fmethod))
        for m in pat.finditer(code):
            qual = m.group(2)
            if qual is not None and qual != fcls:
                continue
            pos = m.start()
            cls, method, closure = locate(blocks, pos)
            if qual is None and cls != fcls:
                continue
            reference = bool(m.group(1))
            if not reference and not closure:
                continue
            # the declaration of the method itself is not a reference
            line = code.count("\n", 0, pos) + 1
            refs.append(((rel, fcls, fmethod, "reference" if reference else "closure", cls, method), line))
    return refs


def find_dynamic_calls(rel, text):
    """Returns the lines of the dynamic calls of static methods and of the class lookups in a source of a server module
    whose names are not string literals."""
    if not SERVER_SOURCE_RE.match(rel):
        return []
    code, strings = strip_code(text)
    literals = dict(strings)

    def allowed(pos):
        m = LITERAL_NAMES_RE.match(code, pos)
        return bool(m) and (literals.get(m.start(1)), literals.get(m.start(2))) in LITERAL_CALLS

    lines = [code.count("\n", 0, m.start()) + 1 for m in DYNAMIC_CALL_RE.finditer(code) if not allowed(m.end())]
    lines += [code.count("\n", 0, m.start()) + 1 for m in FOR_NAME_RE.finditer(code) if m.group(1) not in "\"'"]
    return sorted(lines)


def matching_paren(code, pos):
    """Returns the offset of the parenthesis that closes the one at pos, or -1."""
    depth = 0
    for i in range(pos, len(code)):
        if code[i] == "(":
            depth += 1
        elif code[i] == ")":
            depth -= 1
            if not depth:
                return i
    return -1


def find_brackets(rel, text):
    """Returns the calls of the handler's bracket methods in a source: a list of dicts with line, name, cls, method,
    closure, reference and frame_arg (the first argument is the marker of the frame); declarations are skipped."""
    if not (SERVER_SOURCE_RE.match(rel) or rel == DEFINING_SOURCE):
        return []
    code, strings = strip_code(text)
    blocks = find_blocks(code)
    calls = []
    for m in BRACKET_RE.finditer(code):
        open_pos = m.end() - 1
        close_pos = matching_paren(code, open_pos)
        rest = code[close_pos + 1:close_pos + 200].lstrip() if close_pos >= 0 else ""
        reference = bool(m.group(1))
        # a declaration: the parameter list is followed by the body (or by a parent constructor list / flags)
        if not reference and rest[:1] == "{":
            continue
        pos = m.start()
        cls, method, closure = locate(blocks, pos)
        calls.append({
            "line": code.count("\n", 0, pos) + 1,
            "name": m.group(2),
            "cls": cls,
            "method": method,
            "closure": closure,
            "reference": reference,
            "frame_arg": bool((FRAME_RESTORE_DATA_ARG_RE if m.group(2) == "restoreData" else FRAME_RESTORE_ARG_RE)
                              .match(code, open_pos + 1)),
            "by_name": False,
        })
    # a call by name: a string literal that is the name of a bracket method
    for pos, lit in strings:
        if lit.strip() in ("saveThreadLocalData", "restoreThreadLocalData", "restoreData"):
            cls, method, closure = locate(blocks, pos)
            calls.append({
                "line": code.count("\n", 0, pos) + 1,
                "name": lit.strip(),
                "cls": cls,
                "method": method,
                "closure": closure,
                "reference": False,
                "frame_arg": False,
                "by_name": True,
            })
    return calls


def check_brackets(sources, problems):
    """Adds the problems of the calls of the handler's bracket methods to problems."""
    saves = Counter()
    restores = Counter()
    frame_restores = Counter()
    by_name = Counter()
    for rel, text in sorted(sources.items()):
        for c in find_brackets(rel, text):
            where = "%s:%d" % (rel, c["line"])
            key = (rel, c["cls"], c["method"])
            if c["by_name"]:
                name_key = key + (c["name"],)
                if c["closure"] or name_key not in ALLOWED_BY_NAME:
                    problems.append("%s: %s() called by name in %s::%s()%s, not the bracket of a handler of another "
                                    "class in a frame method" % (where, c["name"], c["cls"], c["method"],
                                                                 " (in a closure)" if c["closure"] else ""))
                else:
                    by_name[name_key] += 1
            elif c["reference"]:
                problems.append("%s: a call reference to %s()" % (where, c["name"]))
            elif c["closure"]:
                problems.append("%s: %s() in a closure" % (where, c["name"]))
            elif c["name"] == "saveThreadLocalData":
                if key not in ALLOWED_SAVES:
                    problems.append("%s: saveThreadLocalData() in %s::%s(), not ServerFrameMarker::enter(); a "
                                    "handler's code runs only in a server frame" % (where, c["cls"], c["method"]))
                else:
                    saves[key] += 1
            elif c["frame_arg"] and key in EXPECTED:
                frame_restores[key] += 1
            elif key in ALLOWED_RESTORES and c["name"] == "restoreThreadLocalData":
                restores[key] += 1
            else:
                problems.append("%s: %s() in %s::%s(), not with the marker of a frame in a frame method"
                                % (where, c["name"], c["cls"], c["method"]))
    if DEFINING_SOURCE in sources:
        for key, count in sorted(ALLOWED_SAVES.items()):
            if saves[key] != count:
                problems.append("%s: %s::%s() has %d calls of saveThreadLocalData(), expected %d"
                                % (key[0], key[1], key[2], saves[key], count))
    for key, count in sorted(ALLOWED_RESTORES.items()):
        if key[0] in sources and restores[key] != count:
            problems.append("%s: %s::%s() has %d calls of restoreThreadLocalData(), expected %d"
                            % (key[0], key[1], key[2], restores[key], count))
    for key, count in sorted(ALLOWED_BY_NAME.items()):
        if key[0] in sources and by_name[key] != count:
            problems.append("%s: %s::%s() has %d calls of %s() by name, expected %d"
                            % (key[0], key[1], key[2], by_name[key], key[3], count))
    for key, count in sorted(EXPECTED.items()):
        if key[0] in sources and frame_restores[key] != count:
            problems.append("%s: %s::%s() has %d restores with the marker of its frame, expected %d (one for each "
                            "call of ServerFrameMarker::enter())" % (key[0], key[1], key[2], frame_restores[key],
                                                                    count))


def check_sources(sources):
    """Returns the problems of the given sources: a dict of relative path -> text."""
    problems = []
    found = Counter()
    refs = Counter()
    for rel, text in sorted(sources.items()):
        for line in find_dynamic_calls(rel, text):
            problems.append("%s:%d: a dynamic call of a static method or a class lookup by a computed name in a server "
                            "module" % (rel, line))
        for key, line in find_frame_references(rel, text):
            if key not in ALLOWED_REFERENCES:
                problems.append("%s:%d: a %s of the frame method %s::%s() in %s::%s(), not an allowed reference"
                                % (rel, line, "call reference" if key[3] == "reference" else "closure calling",
                                   key[1], key[2], key[4], key[5]))
            else:
                refs[key] += 1
        sites, dynamic = find_sites(text)
        for line in dynamic:
            problems.append("%s:%d: a string names ServerFrameMarker (a dynamic reference to the class)" % (rel, line))
        for s in sites:
            where = "%s:%d" % (rel, s["line"])
            if s["reference"]:
                problems.append("%s: a call reference to ServerFrameMarker::enter()" % where)
            elif s["closure"]:
                problems.append("%s: ServerFrameMarker::enter() in a closure" % where)
            else:
                key = (rel, s["cls"], s["method"])
                if key not in EXPECTED:
                    problems.append("%s: ServerFrameMarker::enter() in %s::%s(), not a handler frame method"
                                    % (where, s["cls"], s["method"]))
                else:
                    found[key] += 1
    for key, count in sorted(EXPECTED.items()):
        if found[key] != count:
            problems.append("%s: %s::%s() has %d calls of ServerFrameMarker::enter(), expected %d"
                            % (key[0], key[1], key[2], found[key], count))
    check_brackets(sources, problems)
    for key, count in sorted(ALLOWED_REFERENCES.items()):
        if key[0] in sources and refs[key] != count:
            problems.append("%s: %s::%s() has %d %ss of the frame method %s::%s(), expected %d"
                            % (key[0], key[4], key[5], refs[key], key[3], key[1], key[2], count))
    return problems


@lru_cache(maxsize=None)
def read_qlib_sources():
    sources = {}
    for path in sorted(QLIB.rglob("*")):
        if path.suffix in (".qm", ".qc") and path.is_file():
            rel = path.relative_to(ROOT).as_posix()
            sources[rel] = path.read_text(encoding="utf-8", errors="replace")
    return sources


def qlib_sources():
    return dict(read_qlib_sources())


def expected_sources(extra_method="", extra_class=""):
    """Synthetic sources with exactly the expected frames and the allowed references to them, plus the given code."""
    def frame(cls, method, calls, body=""):
        lines = "\n".join("        *hash<auto> d%d; ServerFrameMarker tld_marker = ServerFrameMarker::enter(h, \\d%d);\n"
                          "        on_exit h.restoreThreadLocalData(tld_marker, d%d);" % (i, i, i) for i in range(calls))
        return "class %s {\n    private %s(AbstractHttpRequestHandler h) {\n%s\n%s\n    }\n}\n" % (
            cls, method, lines, body)

    def reference(fcls, fmethod, kind, cls, method, count):
        body = "\n".join(("        code c%d = \\%s();" % (i, fmethod)) if kind == "reference"
                         else ("        code c%d = sub () { %s(); };" % (i, fmethod)) for i in range(count))
        return "class %s {\n    private %s() {\n%s\n    }\n}\n" % (cls, method, body)
    src = {}
    for (rel, cls, method), calls in EXPECTED.items():
        body = extra_method if cls == "HttpServer" and method == "handleRoutedRequest" else ""
        if cls == "HttpWebSocketPollOperation":
            body += ("        *hash<auto> o = call_object_method(h, \"saveThreadLocalData\");\n"
                     "        on_exit call_object_method(h, \"restoreThreadLocalData\", o);\n")
        src[rel] = src.get(rel, "") + frame(cls, method, calls, body)
    for (rel, fcls, fmethod, kind, cls, method), count in ALLOWED_REFERENCES.items():
        src[rel] += reference(fcls, fmethod, kind, cls, method, count)
    src["qlib/HttpServer.qm"] += HANDLER_CALLS + extra_class
    src[DEFINING_SOURCE] = DEFINING_BRACKETS
    return src


#! the restore for a handler that can have been deleted
HANDLER_CALLS = """class HandlerCalls {
    static restoreData(*AbstractHttpRequestHandler handler, ServerFrameMarker marker, *hash<auto> data) {
        handler.restoreThreadLocalData(marker, data);
    }
}
"""

#! the calls of the handler's bracket methods in the defining source: the save of ServerFrameMarker::enter() and the
#! default variants with a marker, which call the variants without one, and the names of the methods that
#! ServerFrameMarker::needsFrame() looks for
DEFINING_BRACKETS = """class ServerFrameMarker {
    static ServerFrameMarker enter(AbstractHttpRequestHandler handler, reference<*hash<auto>> data) {
        data = handler.saveThreadLocalData(marker);
    }
    static bool needsFrame(AbstractHttpRequestHandler handler) {
        return name == "saveThreadLocalData" || name == "restoreThreadLocalData";
    }
}
class AbstractHttpRequestHandler {
    *hash<auto> saveThreadLocalData(ServerFrameMarker marker) {
        return saveThreadLocalData();
    }
    restoreThreadLocalData(ServerFrameMarker marker, *hash<auto> data) {
        restoreThreadLocalData(data);
    }
}
"""


class ServerFrameMarkerSitesTest(unittest.TestCase):
    def test_qlib(self):
        sources = qlib_sources()
        # the source that defines the class is scanned too
        self.assertIn(DEFINING_SOURCE, sources)
        self.assertEqual([], check_sources(sources))

    def test_qlib_defines_the_class(self):
        text = (ROOT / DEFINING_SOURCE).read_text(encoding="utf-8")
        self.assertRegex(text, r"public final class ServerFrameMarker\b")
        self.assertRegex(text, r"private:internal constructor\(\)")
        m = re.search(r"const ServerModules = \(([^)]*)\);", text)
        self.assertIsNotNone(m)
        self.assertEqual(["HttpServer", "WebSocketHandler", "HttpServerAsyncIo"],
                         re.findall(r'"(\w+)"', m.group(1)))
        # the static checks scan the sources of exactly these modules
        for mod in re.findall(r'"(\w+)"', m.group(1)):
            self.assertTrue(SERVER_SOURCE_RE.match("qlib/%s.qm" % mod) or SERVER_SOURCE_RE.match("qlib/%s/x.qc" % mod),
                            mod)
        self.assertIsNone(SERVER_SOURCE_RE.match("qlib/ServerSentEventHandler/ServerSentEventHandler.qm"))
        # and the sources that the static checks scan are those of exactly these modules
        alts = re.fullmatch(r"\^qlib/\((.*)\)", SERVER_SOURCE_RE.pattern)
        self.assertIsNotNone(alts)
        scanned = [re.match(r"\w+", a).group(0) for a in alts.group(1).split("|")]
        self.assertEqual(sorted(re.findall(r'"(\w+)"', m.group(1))), sorted(scanned))

    def test_flags_a_call_in_the_defining_source(self):
        src = expected_sources()
        src[DEFINING_SOURCE] += ("class Helper {\n    static helper(AbstractHttpRequestHandler h) {\n"
                                "        *hash<auto> d; ServerFrameMarker m = ServerFrameMarker::enter(h, \\d);\n"
                                "    }\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        line = DEFINING_BRACKETS.count("\n") + 3
        self.assertIn("qlib/HttpServerUtil.qm:%d: ServerFrameMarker::enter() in Helper::helper(), not a handler frame "
                      "method" % line, problems[0])

    def test_expected_sources_pass(self):
        self.assertEqual([], check_sources(expected_sources()))

    def test_comments_are_not_code(self):
        self.assertEqual([], check_sources(expected_sources(
            "        # ServerFrameMarker::enter(h, \\d);\n        /* ServerFrameMarker::enter(h, \\d); */\n")))

    def test_flags_a_closure_in_a_frame_method(self):
        problems = check_sources(expected_sources(
            "        code c = sub () { *hash<auto> d; ServerFrameMarker::enter(h, \\d); };\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("in a closure", problems[0])

    def test_flags_a_typed_closure(self):
        problems = check_sources(expected_sources(
            "        code c = hash<auto> sub (int x) { *hash<auto> d; return ServerFrameMarker::enter(h, \\d); };\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("in a closure", problems[0])

    def test_flags_a_call_reference(self):
        problems = check_sources(expected_sources("        code c = \\ServerFrameMarker::enter();\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("call reference", problems[0])

    def test_flags_a_qualified_call_reference(self):
        problems = check_sources(expected_sources("        code c = \\HttpServer::ServerFrameMarker::enter();\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("call reference", problems[0])

    def test_flags_another_method(self):
        problems = check_sources(expected_sources(extra_class=(
            "class Other {\n    private run(AbstractHttpRequestHandler h) {\n"
            "        *hash<auto> d; ServerFrameMarker::enter(h, \\d);\n    }\n}\n")))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("Other::run()", problems[0])

    def test_flags_another_source(self):
        src = expected_sources()
        src["qlib/Other.qm"] = ("public sub run(AbstractHttpRequestHandler h) {\n"
                                "    *hash<auto> d; HttpServer::ServerFrameMarker::enter(h, \\d);\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("qlib/Other.qm:2", problems[0])

    def test_flags_an_extra_call_in_a_frame_method(self):
        problems = check_sources(expected_sources(
            "        *hash<auto> dx; ServerFrameMarker::enter(h, \\dx);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("has 2 calls", problems[0])

    def test_flags_a_missing_frame(self):
        src = expected_sources()
        del src["qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc"]
        problems = check_sources(src)
        self.assertEqual(2, len(problems), problems)
        self.assertIn("callGotRawMessageControl() has 0 calls", problems[0])
        self.assertIn("processServerFrame() has 0 calls", problems[1])

    def test_flags_a_dynamic_reference(self):
        problems = check_sources(expected_sources(
            "        string n = \"HttpServer::ServerFrameMarker\";\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("dynamic reference", problems[0])

    def test_flags_a_dynamic_reference_in_single_quotes(self):
        problems = check_sources(expected_sources(
            "        string n = 'ServerFrameMarker';\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("dynamic reference", problems[0])

    def test_flags_a_dynamic_static_call(self):
        # a class name built at run time is not visible to the check, so the dynamic call itself fails
        problems = check_sources(expected_sources(
            "        string n = \"Server\" + \"FrameMarker\"; call_static_method(n, \"enter\", h, \\d);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("dynamic call of a static method", problems[0])

    def test_flags_a_dynamic_static_call_with_arguments(self):
        problems = check_sources(expected_sources("        call_static_method_args(n, m, args);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("dynamic call of a static method", problems[0])

    def test_flags_a_dynamic_static_call_with_one_computed_name(self):
        for names in ("\"HttpServer\", m", "n, \"enter\"", "\"Server\" + n, \"enter\"", "\"HttpServer\", \"en\" + m"):
            problems = check_sources(expected_sources("        call_static_method(%s, h);\n" % names))
            self.assertEqual(1, len(problems), (names, problems))
            self.assertIn("dynamic call of a static method", problems[0])

    def test_a_static_call_by_literals_passes(self):
        for name in ("createTrustedBuildCall", "createSystemThreadCall", "createSystemPolicyCall"):
            self.assertEqual([], check_sources(expected_sources(
                "        call_static_method(\"SandboxManager\", \"%s\", c);\n" % name)), name)

    def test_flags_a_static_call_of_the_marker_by_literals(self):
        problems = check_sources(expected_sources(
            "        call_static_method(\"ServerFrameMarker\", \"enter\", h, \\d);\n"))
        self.assertEqual(2, len(problems), problems)
        self.assertTrue(any("dynamic reference" in p for p in problems), problems)

    def test_flags_other_static_calls_by_literals(self):
        # a method that looks a class up by name, and a name that an escape sequence hides
        for names in ("\"Class\", \"forName\", n", "\"Server\\106rameMarker\", \"enter\"",
                      "\"SandboxManager\", \"other\"", "\"Other\", \"createTrustedBuildCall\""):
            problems = check_sources(expected_sources("        call_static_method(%s, h);\n" % names))
            self.assertEqual(1, len(problems), (names, problems))
            self.assertIn("dynamic call of a static method", problems[0])

    def test_flags_a_class_lookup_by_a_computed_name(self):
        problems = check_sources(expected_sources("        Class c = Class::forName(n);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("computed name", problems[0])

    def test_a_class_lookup_by_a_literal_passes(self):
        self.assertEqual([], check_sources(expected_sources(
            "        Class c = Class::forName(\"HttpServer::HttpServer\");\n")))

    def test_a_dynamic_call_outside_the_server_modules_passes(self):
        # the markers of other modules' code never pass, so their dynamic calls cannot reach a live frame
        src = expected_sources()
        src["qlib/Other.qm"] = "public sub run(string n) {\n    call_static_method(n, \"x\");\n}\n"
        self.assertEqual([], check_sources(src))

    def test_flags_a_new_call_reference_to_a_frame_method(self):
        src = expected_sources()
        src["qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc"] += (
            "class HttpWebSocketPollOperation {\n    private leak() {\n        code c = \\processServerFrame();\n"
            "    }\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("call reference of the frame method HttpWebSocketPollOperation::processServerFrame() in "
                      "HttpWebSocketPollOperation::leak()", problems[0])

    def test_flags_a_new_closure_calling_a_frame_method(self):
        src = expected_sources()
        src["qlib/WebSocketHandler.qm"] += (
            "class WebSocketHandler {\n    private leak() {\n        code c = sub () { self.endAsyncConnection(); };\n"
            "    }\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("closure calling of the frame method WebSocketHandler::endAsyncConnection()", problems[0])

    def test_flags_a_qualified_closure_calling_a_frame_method(self):
        src = expected_sources()
        src["qlib/HttpServer.qm"] += (
            "class Other {\n    private leak() {\n        code c = sub () { ResponseAfterSendNotifier::call(); };\n"
            "    }\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("ResponseAfterSendNotifier::call() in Other::leak()", problems[0])

    def test_a_call_of_another_objects_method_of_the_same_name_passes(self):
        src = expected_sources()
        src["qlib/HttpServer.qm"] += (
            "class Other {\n    private run(object o) {\n"
            "        code c = sub () { o.handleRoutedRequest(); o.call(); };\n"
            "    }\n}\n")
        self.assertEqual([], check_sources(src))

    def test_flags_a_missing_allowed_reference(self):
        src = expected_sources()
        src["qlib/HttpServer.qm"] = src["qlib/HttpServer.qm"].replace("\\handleRequest()", "NOTHING")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("HttpServer::getListener() has 0 references", problems[0])

    def test_flags_a_new_reference_to_a_frame_entry(self):
        src = expected_sources(extra_class=(
            "class HttpServer {\n    private:internal code leakEntry() {\n"
            "        return \\handleRequest();\n    }\n}\n"))
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("call reference of the frame method HttpServer::handleRequest() in HttpServer::leakEntry()",
                      problems[0])

    def test_flags_a_new_closure_calling_a_frame_entry(self):
        src = expected_sources(extra_class=(
            "class HttpServer {\n    private:internal code leakEntry() {\n"
            "        return sub () { handleRequest(); };\n    }\n}\n"))
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("a closure calling of the frame method HttpServer::handleRequest() in HttpServer::leakEntry()",
                      problems[0])

    def test_a_hash_in_a_regex_is_not_a_comment(self):
        problems = check_sources(expected_sources(
            "        bool b = (s =~ /a#b/); *hash<auto> dx; ServerFrameMarker::enter(h, \\dx);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("has 2 calls", problems[0])

    def test_a_quote_in_a_regex_does_not_start_a_string(self):
        problems = check_sources(expected_sources(
            "        s =~ s/'/x/g;\n        *hash<auto> dx; ServerFrameMarker::enter(h, \\dx);\n        s =~ s/'/x/;\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("has 2 calls", problems[0])

    def test_flags_a_closure_with_a_hash_parameter_default(self):
        problems = check_sources(expected_sources(
            "        code c = sub (hash<auto> o = {}) { *hash<auto> d; ServerFrameMarker::enter(h, \\d); };\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("in a closure", problems[0])

    def test_flags_a_save_without_a_marker(self):
        # qore#9079: the notification of an abandoned upgrade saved the handler's data without a marker
        problems = check_sources(expected_sources(extra_class=(
            "class UpgradeGuard {\n    fire(AbstractHttpRequestHandler h) {\n"
            "        *hash<auto> d = h.saveThreadLocalData();\n        on_exit h.restoreThreadLocalData(d);\n"
            "        h.upgradeAbandoned();\n    }\n}\n")))
        self.assertEqual(2, len(problems), problems)
        self.assertIn("saveThreadLocalData() in UpgradeGuard::fire(), not ServerFrameMarker::enter()", problems[0])
        self.assertIn("restoreThreadLocalData() in UpgradeGuard::fire(), not with the marker of a frame", problems[1])

    def test_flags_a_save_without_a_marker_in_a_frame_method(self):
        problems = check_sources(expected_sources(
            "        *hash<auto> x = h.saveThreadLocalData();\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("saveThreadLocalData() in HttpServer::handleRoutedRequest()", problems[0])

    def test_flags_a_save_with_another_marker(self):
        problems = check_sources(expected_sources(
            "        *hash<auto> x = h.saveThreadLocalData(m);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("saveThreadLocalData() in HttpServer::handleRoutedRequest()", problems[0])

    def test_flags_a_restore_without_the_frame_marker(self):
        problems = check_sources(expected_sources(
            "        h.restoreThreadLocalData(other_marker, d0);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("restoreThreadLocalData() in HttpServer::handleRoutedRequest(), not with the marker", problems[0])

    def test_flags_an_extra_restore_in_a_frame_method(self):
        problems = check_sources(expected_sources(
            "        h.restoreThreadLocalData(tld_marker, d0);\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("HttpServer::handleRoutedRequest() has 2 restores with the marker of its frame, expected 1",
                      problems[0])

    def test_flags_a_missing_restore_in_a_frame_method(self):
        src = expected_sources()
        src["qlib/WebSocketHandler.qm"] = src["qlib/WebSocketHandler.qm"].replace(
            "on_exit h.restoreThreadLocalData(tld_marker, d0);", "", 1)
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("has 0 restores with the marker of its frame, expected 1", problems[0])

    def test_restore_data_restores_a_frame(self):
        src = expected_sources()
        src["qlib/HttpServer.qm"] = src["qlib/HttpServer.qm"].replace(
            "on_exit h.restoreThreadLocalData(tld_marker, d0);",
            "on_exit Priv::HandlerCalls::restoreData(h, tld_marker, d0);")
        self.assertNotIn("h.restoreThreadLocalData(", src["qlib/HttpServer.qm"])
        self.assertEqual([], check_sources(src))

    def test_flags_restore_data_elsewhere(self):
        for body, text in (
            # another marker in a frame method
            ("Priv::HandlerCalls::restoreData(h, other_marker, d0);",
             "restoreData() in HttpServer::handleRoutedRequest(), not with the marker"),
            # one restore too many in a frame method
            ("Priv::HandlerCalls::restoreData(h, tld_marker, d0);",
             "HttpServer::handleRoutedRequest() has 2 restores with the marker of its frame, expected 1"),
            ("code c = \\Priv::HandlerCalls::restoreData();", "a call reference to restoreData()"),
            ("code c = sub () { Priv::HandlerCalls::restoreData(h, tld_marker, d0); };", "restoreData() in a closure"),
            ("string n = \"restoreData\";", "restoreData() called by name in HttpServer::handleRoutedRequest()"),
        ):
            with self.subTest(body=body):
                problems = check_sources(expected_sources("        " + body + "\n"))
                self.assertEqual(1, len(problems), problems)
                self.assertIn(text, problems[0])
        # the marker's name does not help outside the frame methods
        problems = check_sources(expected_sources(extra_class=(
            "class Other {\n    static run(AbstractHttpRequestHandler h, ServerFrameMarker tld_marker) {\n"
            "        HandlerCalls::restoreData(h, tld_marker);\n"
            "        HandlerCalls::restoreData(h, tld_marker, {});\n    }\n}\n")))
        self.assertEqual(2, len(problems), problems)
        for problem in problems:
            self.assertIn("restoreData() in Other::run(), not with the marker", problem)

    def test_flags_another_restore_in_restore_data(self):
        call = "handler.restoreThreadLocalData(marker, data);"
        for new, count in (("", 0), (call + " " + call, 2)):
            src = expected_sources()
            src["qlib/HttpServer.qm"] = src["qlib/HttpServer.qm"].replace(call, new)
            problems = check_sources(src)
            self.assertEqual(1, len(problems), problems)
            self.assertIn("HandlerCalls::restoreData() has %d calls of restoreThreadLocalData(), expected 1" % count,
                          problems[0])

    def test_flags_a_bracket_call_reference(self):
        problems = check_sources(expected_sources(
            "        code c = \\h.saveThreadLocalData();\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("a call reference to saveThreadLocalData()", problems[0])

    def test_flags_a_bracket_call_in_a_closure(self):
        problems = check_sources(expected_sources(
            "        code c = sub () { h.restoreThreadLocalData(tld_marker, d0); };\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("restoreThreadLocalData() in a closure", problems[0])

    def test_flags_an_extra_save_in_the_defining_source(self):
        src = expected_sources()
        src[DEFINING_SOURCE] += ("class Helper {\n    static helper(AbstractHttpRequestHandler h) {\n"
                                 "        h.saveThreadLocalData();\n    }\n}\n")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("saveThreadLocalData() in Helper::helper()", problems[0])

    def test_flags_a_missing_save_in_enter(self):
        src = expected_sources()
        src[DEFINING_SOURCE] = src[DEFINING_SOURCE].replace("data = handler.saveThreadLocalData(marker);", "")
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("ServerFrameMarker::enter() has 0 calls of saveThreadLocalData(), expected 1", problems[0])

    def test_bracket_calls_outside_the_server_sources_pass(self):
        src = expected_sources()
        src["qlib/Other.qm"] = "class O {\n    run(AbstractHttpRequestHandler h) {\n        h.saveThreadLocalData();\n    }\n}\n"
        self.assertEqual([], check_sources(src))

    def test_flags_a_bracket_call_by_name_elsewhere(self):
        problems = check_sources(expected_sources(extra_class=(
            "class UpgradeGuard {\n    fire(AbstractHttpRequestHandler h) {\n"
            "        *hash<auto> d = call_object_method(h, \"saveThreadLocalData\");\n"
            "        on_exit call_object_method_args(h, \"restoreThreadLocalData\", (d,));\n    }\n}\n")))
        self.assertEqual(2, len(problems), problems)
        self.assertIn("saveThreadLocalData() called by name in UpgradeGuard::fire()", problems[0])
        self.assertIn("restoreThreadLocalData() called by name in UpgradeGuard::fire()", problems[1])

    def test_flags_a_bracket_name_in_the_defining_source_outside_needs_frame(self):
        src = expected_sources()
        src[DEFINING_SOURCE] = src[DEFINING_SOURCE].replace("data = handler.saveThreadLocalData(marker);",
            "data = call_object_method(handler, \"saveThreadLocalData\", marker);", 1)
        problems = check_sources(src)
        self.assertEqual(2, len(problems), problems)
        self.assertIn("saveThreadLocalData() called by name in ServerFrameMarker::enter()", problems[0])
        self.assertIn("ServerFrameMarker::enter() has 0 calls of saveThreadLocalData(), expected 1", problems[1])

    def test_flags_a_missing_bracket_name_in_needs_frame(self):
        src = expected_sources()
        src[DEFINING_SOURCE] = src[DEFINING_SOURCE].replace(' || name == "restoreThreadLocalData"', "", 1)
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("ServerFrameMarker::needsFrame() has 0 calls of restoreThreadLocalData() by name, expected 1",
                      problems[0])

    def test_flags_an_extra_bracket_call_by_name_in_the_poll_operation(self):
        src = expected_sources()
        rel = "qlib/HttpServerAsyncIo/HttpWebSocketPollOperation.qc"
        src[rel] = src[rel].replace("on_exit call_object_method(h, \"restoreThreadLocalData\", o);",
            "on_exit call_object_method(h, \"restoreThreadLocalData\", o);\n"
            "        call_object_method(h, \"saveThreadLocalData\");", 1)
        problems = check_sources(src)
        self.assertEqual(1, len(problems), problems)
        self.assertIn("has 2 calls of saveThreadLocalData() by name, expected 1", problems[0])

    def test_flags_a_bracket_call_by_name_in_a_closure(self):
        problems = check_sources(expected_sources(
            "        code c = sub () { call_object_method(h, \"saveThreadLocalData\"); };\n"))
        self.assertEqual(1, len(problems), problems)
        self.assertIn("(in a closure)", problems[0])

    def test_no_server_module_closure_reaches_enter(self):
        # a closure of a server module that tenant code could call cannot reach enter() today: no closure or call
        # reference in qlib calls enter(), and every closure or call reference to a frame method is one of the
        # allowed references, which the server hands only to its own objects
        for rel, text in qlib_sources().items():
            sites, dynamic = find_sites(text)
            for site in sites:
                self.assertFalse(site["closure"], "%s:%d" % (rel, site["line"]))
                self.assertFalse(site["reference"], "%s:%d" % (rel, site["line"]))
            for key, line in find_frame_references(rel, text):
                self.assertIn(key, ALLOWED_REFERENCES, "%s:%d" % (rel, line))


if __name__ == "__main__":
    unittest.main()
