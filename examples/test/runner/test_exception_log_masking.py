#!/usr/bin/env python3
r"""The log calls of the user modules give the code, text and argument of an exception only masked (qore#9272).

The description and the argument of an exception that is raised in a network or connection path can carry a request
URL with a token in its query, a request header or a response body.  A log call of a module in qlib/ (a call of a
method or function named like a logger: log*(), *Log*(), *_log(), info(), debug(), warn(), warning(), trace(),
fatal(), error(), printf(), print() and their qualified forms, and a logging or warning callback: cb(), *_cb(),
*callback(), *Callback(), warning_*()) therefore gives them only through the masking functions of the Logger module,
or of the HttpServerUtil module, which use them:
- the text of an exception through log_get_masked_exception_string() (or http_get_masked_exception_string()), never
  get_exception_string() alone;
- the error code and the description together through log_get_masked_exception_summary(), and the error code alone
  through log_get_masked_exception_code(), never <ex>.err alone (a comparison with it gives nothing of it);
- the description alone through log_get_masked_exception_desc(), never <ex>.desc alone, and not through log_mask_data()
  or http_mask_data(), which raise a type error for a description that is not a string;
- the argument through log_mask_value() (or http_mask_value()), never <ex>.arg alone, nor a key of it
  (<ex>.arg.body, <ex>.arg{"headers"}) other than the scalar keys and methods of SCALAR_ARG_KEYS and
  SCALAR_ARG_METHODS (such as <ex>.arg.status_code);
- not as a subscript of the exception with its description or argument (<ex>{"err", "desc"});
- not the chained exception (<ex>.next), a whole exception with its own description and argument, other than through
  log_get_masked_exception_string() (or http_get_masked_exception_string()).

The log calls made with call_function(\<log call>, ...) and call_object_method(<obj>, "<log call>", ...) (and their
*_args forms) are scanned as log calls.

An exception is a variable of the type hash<ExceptionInfo> of the file (of a catch block, a parameter or a local
variable), a variable of the type hash<auto> named like an exception (ex*, e, err, error, exception), a variable
assigned the result of a getError() or getException() call, $1 (the exception of an on_error block), a variable
assigned a whole exception (hash<auto> h = ex;) in the rest of its block, or the member "ex", "exception" or "error"
of a value (the exception of a result or an event, such as result.ex).  A value is
masked if it is in the arguments of a call whose name has "mask" in it (any masking function or method of a module,
such as maskData() of RestHandler).

A variable that is assigned (= or +=) an unmasked exception value, directly or from another such variable, holds one
from that assignment to the end of the block of its declaration (or of the assignment, if the declaration is not
found): a log call that gives the variable there gives the value.  A key or a member of the variable gives it only
if the variable was assigned a hash or list literal with the value ({"d": ex.desc}); otherwise a key is taken for a
part of a value that holds the text elsewhere (such as the code of a response hash whose body has it).

Known limitations: the scan is textual and per file.  It does not follow a value that is given to another function or
method (a parameter of a log helper is not an exception unless typed as one or named like one), stored in a member of
an object or in a variable of another scope, given in a list to call_function_args(), or logged by a call through a
code variable (code c = \logError; c(...)).  The sites that do so are checked by review and by the tests of
qlib/LogCredentials.

A call that the scan finds and that does not log the value of a network or connection path is listed in ALLOWED with the
reason and the number of the calls of the file with that text of their first line; a file whose log calls give no such
value is listed in ALLOWED_FILES with the reason.  An entry that matches no call or another number of calls fails, so
the lists follow the code.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a log call: a method or function named like a logger, also qualified (Logger::LoggerWrapper::error(), obj.logError())
LOG_CALL = re.compile(r"(?<![\w.$])(?:[\w:]+(?:\.|::))?(\w*[Ll]og(?:[A-Z]\w*)?|info|debug|warn|warning|trace|fatal|"
                      r"error|printf|vprintf|print|cb|\w+_cb|\w*[Cc]allback|\w+_log|log_error|log_warn\w*|"
                      r"warning_\w+)\s*\(")
# a log call that formats its arguments (a whole exception given to one is formatted with its description)
FORMATTER = re.compile(r"log(?:Intern|Error|ErrorIntern|Info|Debug|Dbg|Warn|Trace|Fatal)?|error|info|debug|warn|"
                       r"warning|trace|fatal|detail|printf|print")
# an indirect call: call_function(\<function or method>, ...), call_object_method(<obj>, "<method>", ...) and their
# *_args forms; the group is the name called (the arguments that follow are scanned as those of a log call)
INDIRECT_CALL = re.compile(r"\bcall_function(?:_args)?\s*\(\s*\\\s*([\w:.]+?)(?:\s*\(\s*\))?\s*,|"
                           r"\bcall_object_method(?:_args)?\s*\(\s*[^,()]+,\s*\"(\w+)\"\s*,")
# the name of a function or method declaration, which is not a call: a type or a modifier before the name
DECLARATION = re.compile(r"(?:\b(?:sub|private|public|static|synchronized|abstract|final|deprecated|nothing|string|"
                         r"int|bool|auto|float|number|date|binary|list|hash|code|object|\*\w+|\w+>)\s+)$")
# an exception variable: of a catch block, a parameter or a local variable
CATCH_VAR = re.compile(r"\*?\bhash\s*<\s*(?:Qore::)?ExceptionInfo\s*>\s*(\w+)")
# an exception hash that is not typed as one: a hash<auto> variable or parameter with the name of an exception, or a
# variable assigned the error of an operation (getError(), getException())
AUTO_EX_VAR = re.compile(r"\*?\bhash\s*<\s*auto\s*>\s*(ex\w*|e|err|error|exception)\b")
GET_ERROR_VAR = re.compile(r"(?<![\w.$])(\w+)\s*=(?!=)\s*[\w.:]*\bget(?:Error|Exception)\s*\(")
# an assignment to a variable: "=" or "+=" (not "==", "<=", ...), not to a member of a hash or an object
ASSIGN = re.compile(r"(?<![\w.$>])(\w+)\s*(\+=|=)(?!=)")
# words that are not variables
NOT_VARS = {"return", "if", "while", "for", "foreach", "switch", "case", "else", "new", "throw"}
# the call of a masking function or method
MASK_CALL = re.compile(r"(?<![\w$])[\w:.]*mask\w*\s*\(", re.I)

# what follows a value that is not compared, matched or tested
NOT_COMPARED = r"(?!\s*(?:[=!]==?|=~|!~|\.))"

# files whose log calls give no value of a network or connection path: file relative to qlib -> reason
ALLOWED_FILES = {
    "Util.qm": "implements get_exception_string(); its own errors are of local code",
    "Logger.qm": "implements the masking functions and the logger, which writes the messages that it is given",
    "QUnit.qm": "the test framework, which reports the exceptions of the tests that it runs",
    "QLS": "the language server, which reports errors in the local sources that it parses",
    "ProviderIndex": "builds the local index of data provider modules, from the local module files",
    "ProviderIndexUtil": "reads the local index of data provider modules",
    "DebugLinenoiseCmdLine.qm": "the interactive terminal of the debugger, which shows the errors of its local "
                                "commands",
}

# the reason of the errors of loading the data provider modules named in QORE_DATA_PROVIDERS
QdpLoadError = ("an error loading a data provider module named in QORE_DATA_PROVIDERS, written to the standard error "
                "stream of the process that sets the variable; not a log")

# calls that the scan finds that do not log a value of a network or connection path: (file relative to qlib, the
# first line of the call, stripped) -> reason, or (number of the calls with that first line, reason) if there is more
# than one
ALLOWED = {
    ("DataProvider/DataProvider.qc",
     'stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS module %y %s: %s: %s\\n", mod, get_ex_pos(ex),'): QdpLoadError,
    ("DataProvider/DataProvider.qc",
     'stderr.printf("ERROR: error in QORE_DATA_PROVIDERS module %y %s registration function: %s: "'): QdpLoadError,
    ("DataProvider/DataProvider.qc",
     'stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS module %y %s: %s: %s\\n", mod,'): QdpLoadError,
    ("DataProvider/DataProvider.qc",
     'stderr.printf("ERROR: error in QORE_DATA_PROVIDERS module %y %s registration function: "'): QdpLoadError,
    ("DataProvider/DataProvider.qc",
     'stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS provider module %y %s: %s: %s\\n",'): QdpLoadError,
    ("FileLocationHandler/FileLocationHandler.qc",
     'stderr.printf("error loading FileLocationHandler module %y: %s\\n", handler,'):
        "an error loading a location handler module named in the environment, written to the standard error stream; "
        "not a log",
    ("DatasourceProvider.qm", 'stdout.printf("%s: %s\\n", ex.err, ex.desc);'):
        "the verbose output of get_ds_hash() that the caller asks for on its terminal, not a log; the module has no "
        "datasource string to mask with mask_ds_text() there",
    ("Mapper.qm", 'error("%s: %s", ex.err, ex.desc);'):
        "Mapper::error() throws MAP-ERROR with the text; it does not log",
    ("Schema/DataSchemaLoader.qc",
     'issues.error(ex.err, "INVALID-DEFINITION", NOTHING, sprintf("%s: %s", ex.err, ex.desc));'):
        (2, "an issue of the validation result of a local schema definition, which the caller gets; not a log"),
    ("DataProvider/DataProvider.qc", 'failure_callback(<DataProviderEnvironmentLoadFailureInfo>{'):
        (3, "the failure callback of the QORE_DATA_PROVIDERS load gets the error of the module as documented "
            "(DataProviderEnvironmentLoadFailureInfo), as the caller's own exception would; not a log"),
    ("DataProvider/AbstractDataProvider.qc", 'error("OPTION-VALUE-ERROR", "%s", type_error);'):
        "AbstractDataProvider::error() throws the text to the caller that gave the option value; it does not log",
    ("RestClientIo.qm", 'options.retry_callback(<RestRetryEvent>{'):
        "the retry callback gets the error code that the caller would catch, by which it decides; not a log",
    ("BedrockRestClient.qm", 'error_cb(ex.err == "LLM-CANCELLED" ? ex : makeException("LLM-ERROR",'):
        "the error callback of the asynchronous request gets the exception of the request, as the caller of the "
        "synchronous request would; not a log",
    ("McpClient/McpClient.qc", 'invokeCallback("onError", (("Failed to parse SSE message: " + ex.desc),));'):
        (2, "the onError callback gets the message unmasked, as documented for onError (its own log line is masked); "
            "not a log"),
    ("McpClient/McpClient.qc",
     'invokeCallback("onError", (sprintf("failed to answer server request: %s", ex.desc),));'):
        "the onError callback gets the message unmasked, as documented for onError (its own log line is masked); not "
        "a log",
    ("EdifactUtil/Edifact01DirectoryCache.qc", 'stderr.printf("%s\\n", msg);'):
        "an error loading the local EDIFACT directory cache file, written to the standard error stream when the "
        "caller gives no warning list; not of a network or connection path",
    ("DebugCmdLine.qm", 'string outs = tc.error(what) + sprintf(" (thread %d%s)", data.tid,'):
        "the terminal output of the debugger (tc.error() colors the text), which shows the errors of the debugged "
        "program unmasked as the output of its interactive commands; not a log",
    ("Krb5Util/Krb5Util.qm", 'logRenewAndStore(logger, sprintf("TGT renewal failed principal=%y error=%y",'):
        "an error of the local Kerberos library renewing a ticket; it carries no HTTP request, header or body",
}


# a regular expression follows "=~", "!~" or "case"; the group is its kind: none or m (match), x (extraction),
# s (substitution) or tr (transliteration)
REGEX = re.compile(r"(?:=~|!~|\bcase\b)\s*(m|x|s|tr)?([/{])")


def literal_end(src, i):
    """Returns the position after the string or the regular expression at the position, or -1 if there is none

    A regular expression is recognized at the operator in front of it: its quotes, slashes and "#" characters are no
    strings and no comments.  A string in single quotes has no escapes.
    """
    n = len(src)
    if src[i] == "'":
        end = src.find("'", i + 1)
        return n if end < 0 else end + 1
    if src[i] == '"':
        j = i + 1
        while j < n and src[j] != '"':
            j += 2 if src[j] == "\\" else 1
        return min(j + 1, n)
    m = REGEX.match(src, i) if src[i] in "=!c" and (src[i] != "c" or i == 0 or not (src[i - 1].isalnum() or
                                                                                 src[i - 1] in "_.$")) else None
    if not m:
        return -1
    j = m.end()
    for part in range(2 if m.group(1) in ("s", "tr") else 1):
        if m.group(2) == "/":
            while j < n and src[j] != "/":
                j += 2 if src[j] == "\\" else 1
            j += 1
            continue
        if part:
            j = src.find("{", j) + 1
        depth = 1
        while j < n:
            if src[j] == "\\":
                j += 1
            elif src[j] in "{}":
                depth += 1 if src[j] == "{" else -1
                if not depth:
                    break
            j += 1
        j += 1
    return min(j, n)


def strip_keep_keys(src):
    """Returns the source with comments and the contents of string literals removed, as strip_code() of
    test_lent_connection_source.py does, except the contents of a literal that is a key (an identifier after "{", ".",
    "," or ".("), so that ex{"desc"}, ex."desc", ex.("desc") and ex.arg{"body"} keep their keys; lines are kept
    """
    out = []
    # the last two characters of the output that are not white space
    prev = ""
    prev2 = ""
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
        elif c != '"' and literal_end(src, i) > 0:
            # a string in single quotes, or an operator with its regular expression, of which the operator is kept
            j = literal_end(src, i)
            out.append(("" if c == "'" else src[i:i + 4] if c == "c" else src[i:i + 2]) + ' ""' +
                       "\n" * src.count("\n", i, j))
            prev2 = prev
            prev = '"'
            i = j
        elif c == '"':
            j = literal_end(src, i) - 1
            content = src[i + 1:j]
            is_key = prev in ("{", ".", ",") or (prev == "(" and prev2 == ".")
            if is_key and re.fullmatch(r"[A-Za-z_][\w-]*", content):
                out.append('"%s"' % content)
            else:
                out.append('""' + "\n" * src.count("\n", i, min(j + 1, n)))
            prev2 = prev
            prev = '"'
            i = j + 1
        else:
            out.append(c)
            if not c.isspace():
                prev2 = prev
                prev = c
            i += 1
    return "".join(out)


def closing_paren(src, start):
    """Returns the index of the parenthesis that closes the one at the index given, or -1"""
    depth = 0
    for i in range(start, len(src)):
        c = src[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


def masked_spans(args, offset):
    """Returns the spans of the arguments of the masking calls in the text"""
    spans = []
    for m in MASK_CALL.finditer(args):
        end = closing_paren(args, m.end() - 1)
        if end > 0:
            spans.append((offset + m.start(), offset + end, m.group(0)))
    return spans


# the keys of the argument of an exception that hold a scalar value that is logged as it is
# (not "code", which can be an authorization code, nor "outcome", which can be a hash with request data)
SCALAR_ARG_KEYS = {"status_code", "status", "status_message", "attempts", "err", "error_code", "extended_code"}
# the methods of the argument of an exception that give a scalar value
SCALAR_ARG_METHODS = {"typeCode", "type", "hasKey", "hasKeyValue", "val", "size", "empty", "lsize", "sizep",
                      "typeName", "fullType"}


def arg_use(rest):
    """Returns what the text that follows <ex>.arg gives if it is not a scalar value: ".arg", ".arg.<key>", or
    NOTHING (None) for a scalar key or method
    """
    # a quoted key is matched whole ("status-text" is not "status")
    m = re.match(r"\s*\.\s*(?:\"([\w-]+)\"|(\w+)\s*(\()?)", rest)
    if m:
        if m.group(1):
            return None if m.group(1) in SCALAR_ARG_KEYS else ".arg.%s" % m.group(1)
        if m.group(3):
            return None if m.group(2) in SCALAR_ARG_METHODS else ".arg.%s()" % m.group(2)
        return None if m.group(2) in SCALAR_ARG_KEYS else ".arg.%s" % m.group(2)
    m = re.match(r"\s*\{([^{}]*)\}", rest)
    if m:
        keys = re.findall(r"\"([\w-]+)\"", m.group(1))
        if keys and len(keys) == len(m.group(1).split(",")) and all(k in SCALAR_ARG_KEYS for k in keys):
            return None
        return ".arg{%s}" % ",".join(keys) if keys else ".arg{...}"
    return ".arg"


def depth_at(text, pos):
    """Returns the depth of the parentheses, brackets and braces of the text at the position"""
    depth = 0
    for c in text[:pos]:
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
    return depth


def unmasked_values(src, args_start, args_end, exvars, tainted=None, formatter=False, typed=None):
    """Returns the unmasked exception values that the text gives: the values themselves, and the variables of
    ``tainted`` ({name: [(start, scope end), ...]}) that hold one at that point
    """
    args = src[args_start:args_end]
    spans = masked_spans(args, args_start)
    exrx = "(?:%s)" % "|".join(re.escape(v) for v in sorted(exvars)) if exvars else None
    found = []
    patterns = [
        (re.compile(r"(?<![\w$])get_exception_string\s*\("), "get_exception_string()"),
        # the exception of a result or an event (result.ex, data.error, rh.error, ...)
        (re.compile(r"(?<![\w$])(?:[\w$]+\s*\.\s*)+(?:ex|exception|error)\s*\.\s*desc\b"), "<value>.ex.desc"),
        (re.compile(r"(?<![\w$])(?:[\w$]+\s*\.\s*)+(?:ex|exception|error)\s*\.\s*err\b" + NOT_COMPARED),
         "<value>.ex.err"),
    ]
    if exrx:
        # also ex."desc" and ex.("desc")
        patterns.append((re.compile(r"(?<![\w.$\"])%s\s*\.\s*(?:\"?desc\b|\(\s*\"desc\"\s*\))" % exrx), ".desc"))
        # the error code, as a value: a comparison with it gives nothing of it
        patterns.append((re.compile(r"(?<![\w.$\"])%s\s*\.\s*(?:\"?err\b\"?|\(\s*\"err\"\s*\))" % exrx + NOT_COMPARED),
                         ".err"))
        # the chained exception, a whole exception with its own description and argument: ex.next, ex."next",
        # ex.("next")
        patterns.append((re.compile(r"(?<![\w.$\"])%s\s*\.\s*(?:\"?next\b|\(\s*\"next\"\s*\))" % exrx), ".next"))
        # a subscript of the exception with its description, argument or chained exception: ex{"desc"},
        # ex{"err", "desc"}, ex{"next"}
        patterns.append((re.compile(r"(?<![\w.$\"])%s\s*\{[^{}]*\"(?:desc|arg|next)\"[^{}]*\}" % exrx),
                         "ex{desc/arg}"))
    for rx, what in patterns:
        for m in rx.finditer(args):
            pos = args_start + m.start()
            wrappers = [s for s in spans if s[0] < pos < s[1]]
            if not wrappers:
                found.append(what)
            elif what == ".desc" and all(re.match(r"(?:\w+::)?(?:http|log)_mask_data\s*\(", w[2]) and
                                         re.match(r"\s*%s\s*\.\s*desc\s*\)" % exrx,
                                                  src[w[0] + len(w[2]):w[1] + 1])
                                         for w in wrappers):
                found.append("mask_data(.desc), which raises a type error for a description that is not a string")
    # the argument: itself or a key of it, unless the key or the method called gives a scalar value (such as the
    # status code of an HTTP error)
    if exrx:
        for m in re.finditer(r"(?<![\w.$\"])%s\s*\.\s*(?:\"?arg\b\"?|\(\s*\"arg\"\s*\))" % exrx, args):
            pos = args_start + m.start()
            if any(s[0] < pos < s[1] for s in spans):
                continue
            what = arg_use(args[m.end():])
            if what:
                found.append(what)
    # the whole exception as an argument of a formatting log call (such as logError("%y", ex)), which formats its
    # description and argument; an exception given to another call (a log helper, which is scanned itself) is not
    # only the variables of the type hash<ExceptionInfo>: a variable named like an exception can be its error code
    if typed and formatter:
        typedrx = "(?:%s)" % "|".join(re.escape(v) for v in sorted(typed))
        for m in re.finditer(r"(?<![\w.$\\])(%s)\b(?!\s*(?:[.{\[(?]|=(?!=)|\+=))" % typedrx, args):
            pos = args_start + m.start()
            if depth_at(args, m.start()) == 0 and any(start < pos < end for start, end in typed[m.group(1)]):
                found.append("the exception")
    for name, ranges in (tainted or {}).items():
        # the variable as a whole value, not assigned; a key or a member of it (such as the code of a response hash
        # whose body has the text) only if it was assigned a hash or list literal with the value
        for m in re.finditer(r"(?<![\w.$\"])%s\b(?!\s*(?:=(?!=)|\+=))" % re.escape(name), args):
            pos = args_start + m.start()
            member = re.match(r"\s*[.{\[]", args[m.end():]) is not None
            if not any(start < pos < end and (not member or literal) for start, end, literal in ranges):
                continue
            if any(s[0] < pos < s[1] for s in spans):
                continue
            found.append("variable %s with an unmasked exception value" % name)
            break
    return found


def block_of(src, pos):
    """Returns the span of the innermost block (braces) that contains the position"""
    depth = 0
    start = 0
    for i in range(pos - 1, -1, -1):
        c = src[i]
        if c == "}":
            depth += 1
        elif c == "{":
            if depth == 0:
                start = i
                break
            depth -= 1
    depth = 0
    for i in range(pos, len(src)):
        c = src[i]
        if c == "{":
            depth += 1
        elif c == "}":
            if depth == 0:
                return start, i
            depth -= 1
    return start, len(src)


def statement_end(src, pos):
    """Returns the position of the ";" that ends the statement at the position (outside parentheses and braces)"""
    depth = 0
    for i in range(pos, len(src)):
        c = src[i]
        if c in "({[":
            depth += 1
        elif c in ")}]":
            if depth == 0:
                return i
            depth -= 1
        elif c == ";" and depth == 0:
            return i
    return len(src)


def tainted_vars(src, exvars):
    """Returns the variables that are assigned an unmasked exception value, each with the spans of the code that
    follows the assignment in the scope of the variable: {name: [(start, end), ...]}
    """
    tainted = {}
    for _ in range(3):
        changed = False
        for m in ASSIGN.finditer(src):
            name = m.group(1)
            if name in NOT_VARS:
                continue
            end = statement_end(src, m.end())
            rhs = src[m.end():end]
            # a quick check first: the text can give an exception value only by one of these names
            if not ("get_exception_string" in rhs or "desc" in rhs or "arg" in rhs or "err" in rhs
                    or any(v in rhs for v in tainted)):
                continue
            if not unmasked_values(src, m.end(), end, exvars, tainted):
                continue
            # the scope: the block of the declaration of the variable, if it is found before the assignment
            decl = None
            for d in re.finditer(r"[\w>*]\s+%s\s*[;=]" % re.escape(name), src[:m.start() + len(name) + 2]):
                decl = d
            scope = block_of(src, decl.start() if decl else m.start())
            # a hash or list literal: its keys and elements hold the value
            literal = re.match(r"\s*(?:<[\w:<>, ]+>\s*)?[{(]", rhs) is not None
            rng = (end, scope[1], literal)
            if rng not in tainted.get(name, []):
                tainted.setdefault(name, []).append(rng)
                changed = True
        if not changed:
            break
    return tainted


def typed_vars(src):
    """Returns the variables of the type hash<ExceptionInfo> with the spans of their scopes: {name: [(start, end)]}

    The scope of a parameter or of the exception of a catch block is the block that follows its parentheses; that of
    a local variable is the rest of the block of its declaration.  $1 is the exception of an on_error block.
    """
    rv = {"$1": [(0, len(src))]}
    for m in CATCH_VAR.finditer(src):
        after = re.match(r"[^;{]*?\)\s*(?:\w[\w\s,<>*:]*)?\{", src[m.end():])
        if after and depth_at(src[m.end():m.end() + after.end()], after.end() - 1) < 0:
            open_brace = m.end() + after.end() - 1
            scope = (m.end(), block_of(src, open_brace + 1)[1])
        else:
            scope = (m.end(), block_of(src, m.start())[1])
        rv.setdefault(m.group(1), []).append(scope)
    return rv


def scan(path):
    """Returns the log calls of a file that give an unmasked exception value: [(line, first line, [what, ...])]"""
    text = path.read_text(errors="replace")
    src = strip_keep_keys(text)
    lines = text.split("\n")
    typed = typed_vars(src)
    # a variable assigned a whole exception (hash<auto> h = ex;) is an exception in the rest of its block
    for _ in range(2):
        aliasrx = "|".join(re.escape(v) for v in sorted(typed))
        for m in re.finditer(r"(?<![\w.$])(\w+)\s*=(?!=)\s*(%s)\s*;" % aliasrx, src):
            if m.group(1) in NOT_VARS or m.group(1) in typed:
                continue
            if any(start < m.start() < end for start, end in typed[m.group(2)]):
                typed.setdefault(m.group(1), []).append((m.end(), block_of(src, m.start())[1]))
    exvars = set(typed) | set(AUTO_EX_VAR.findall(src)) | set(GET_ERROR_VAR.findall(src))
    tainted = tainted_vars(src, exvars)
    rv = []
    calls = [(m.start(), m.end() - 1, m.group(1), False) for m in LOG_CALL.finditer(src)]
    # a log call made with call_function(\<log call>, ...) or call_object_method(<obj>, "<log call>", ...)
    for m in INDIRECT_CALL.finditer(src):
        name = m.group(1) or m.group(2)
        if LOG_CALL.fullmatch(name + "("):
            calls.append((m.start(), src.index("(", m.start()), name.split(".")[-1].split("::")[-1], True))
    for start, open_paren, name, indirect in sorted(calls):
        line_start = src.rfind("\n", 0, start) + 1
        if not indirect and DECLARATION.search(src[line_start:start]):
            continue
        end = closing_paren(src, open_paren)
        if end < 0:
            continue
        found = unmasked_values(src, open_paren + 1, end, exvars, tainted, FORMATTER.fullmatch(name) is not None,
                                typed)
        if found:
            lineno = src.count("\n", 0, start)
            rv.append((lineno + 1, lines[lineno].strip(), found))
    return rv


def module_files():
    """Returns the module sources of qlib"""
    return sorted(p for p in QLIB.rglob("*") if p.suffix in (".qm", ".qc") and p.is_file())


def allowed_file(rel):
    """Returns True if the file is listed in ALLOWED_FILES (by itself or by its module directory)"""
    return rel in ALLOWED_FILES or rel.split("/")[0] in ALLOWED_FILES


class ExceptionLogMaskingTest(unittest.TestCase):
    def test_log_calls_mask_exceptions(self):
        problems = []
        used = {}
        for path in module_files():
            rel = path.relative_to(QLIB).as_posix()
            if allowed_file(rel):
                continue
            for line, first, found in scan(path):
                key = (rel, first)
                if key in ALLOWED:
                    used[key] = used.get(key, 0) + 1
                    continue
                problems.append("qlib/%s:%d: %s: %s" % (rel, line, ", ".join(found), first))
        self.assertEqual([], problems, "log calls that give an unmasked exception value (see the docstring)")
        self.assertEqual([], sorted(set(ALLOWED) - set(used)), "ALLOWED entries that match no log call")
        # an entry allows the number of calls that it gives: another call with the same text is found
        counts = {key: (val[0] if isinstance(val, tuple) else 1) for key, val in ALLOWED.items()}
        self.assertEqual([], sorted("%s: %r: %d calls, %d allowed" % (key[0], key[1], used[key], counts[key])
                                    for key in used if used[key] != counts[key]),
                         "ALLOWED entries that match another number of log calls")

    def test_allowed_files_exist(self):
        for name in ALLOWED_FILES:
            self.assertTrue((QLIB / name).exists(), name)

    def test_scan_finds_unmasked_values(self):
        """The scan finds each form of an unmasked value and accepts each masked form"""
        import tempfile
        cases = {
            'logError("%s", get_exception_string(ex));': ["get_exception_string()"],
            'logger.info("%s: %s", ex.err, ex.desc);': [".desc", ".err"],
            'Logger::LoggerWrapper::debug("%y", ex.arg);': [".arg"],
            'logError("%s", http_mask_data(ex.desc));':
                ["mask_data(.desc), which raises a type error for a description that is not a string"],
            'logError("%s", log_get_masked_exception_string(ex));': [],
            'logError("%s", http_get_masked_exception_string(ex));': [],
            'logError("%s: %s", ex.err, log_get_masked_exception_desc(ex));': [".err"],
            'logError("%s", log_get_masked_exception_summary(ex));': [],
            # the error code alone
            'logError("%s", ex.err);': [".err"],
            'logError("%s", ex."err");': [".err"],
            'logError("%s", ex.("err"));': [".err"],
            'logError("%s: trying again", log_get_masked_exception_code(ex));': [],
            # quotes and slashes in regular expressions and in strings in single quotes do not hide what follows
            'if (s =~ /["#]/) {} logError("%s", ex.desc);': [".desc"],
            'if (s !~ m/[^"]\\/[#]/) {} logError("%s", ex.desc);': [".desc"],
            's =~ s/"/\'/g; logError("%s", ex.desc);': [".desc"],
            's =~ s{"}{#{}"}; logError("%s", ex.desc);': [".desc"],
            's =~ tr/"/#/; logError("%s", ex.desc);': [".desc"],
            'l = (s =~ x/="([^"]*)"?/)[0]; logError("%s", ex.desc);': [".desc"],
            'switch (s) { case /"/: logError("%s", ex.desc); }': [".desc"],
            'replace(s, \'"\', "x"); logError("%s", ex.desc);': [".desc"],
            'replace(s, \'\\\', "x"); logError("%s", ex.desc);': [".desc"],
            'int i = a / b; string s = "/"; logError("%s", ex.desc);': [".desc"],
            'logError("%s", ex.err == "X" ? "a" : "b");': [],
            'logError("%s", ex.err =~ /^X/ ? "a" : "b");': [],
            'string s = ex.err; logError("%s", s);': ["variable s with an unmasked exception value"],
            'string s = log_get_masked_exception_code(ex); logError("%s", s);': [],
            'logError("%s", result.ex.err);': ["<value>.ex.err"],
            'logError("%s", log_get_masked_exception_code(result.ex));': [],
            'logError("%y", log_mask_value(ex.arg));': [],
            'logError("%s", maskData(get_exception_string(ex)));': [],
            'logError("%s", http_mask_data(sprintf("%s: %s", ex.err, ex.desc)));': [],
            'throw "X", ex.desc;': [],
            'string s = get_exception_string(ex);': [],
            # a variable assigned an unmasked value and logged later in its block
            'string s = sprintf("%s: %s", ex.err, ex.desc); logError("%s", s);':
                ["variable s with an unmasked exception value"],
            'string s = "x"; s += sprintf(": %s", ex.desc); logError("%s", s);':
                ["variable s with an unmasked exception value"],
            'string s = get_exception_string(ex); string t = "a: " + s; logError("%s", t);':
                ["variable t with an unmasked exception value"],
            'string s = get_exception_string(ex); logError("%s", log_mask_data(s));': [],
            'string s = sprintf("%s", log_get_masked_exception_desc(ex)); logError("%s", s);': [],
            'string s = get_exception_string(ex); throw "X", s;': [],
            # logging and warning callbacks
            'cb(sprintf("failed: %s: %s", ex.err, ex.desc));': [".desc", ".err"],
            'warning_callback(ex.desc);': [".desc"],
            'debug_log("%s", ex.desc);': [".desc"],
            'cb(sprintf("failed: %s", log_get_masked_exception_desc(ex)));': [],
            # the exception of a result or an event
            'logError("%s: %s", result.ex.err, result.ex.desc);': ["<value>.ex.desc", "<value>.ex.err"],
            'logError("%s", data.error.desc ?? "x");': ["<value>.ex.desc"],
            'logError("%s", log_get_masked_exception_desc(result.ex));': [],
            'throw result.ex.err, result.ex.desc;': [],
            # the whole exception, formatted by a log call
            'logError("%y", ex);': ["the exception"],
            'logger.info("%s: %N", "x", ex);': ["the exception"],
            'logShutdownException("closing", ex);': [],
            'logError("%s", get_ex_pos(ex));': [],
            # keys of the argument: those that give a body or headers are found, scalar ones are not
            'logError("%y", ex.arg.body);': [".arg.body"],
            'logError("%y", ex.arg{"body"});': [".arg{body}"],
            'logError("%y", ex.arg.headers);': [".arg.headers"],
            'logError("%y", ex.arg."body");': [".arg.body"],
            'logError("%y", ex.arg{"status_code", "body"});': [".arg{status_code,body}"],
            'logError("%d", ex.arg.status_code);': [],
            'logError("%y", ex.arg.outcome);': [".arg.outcome"],
            'logError("%y", ex.arg.code);': [".arg.code"],
            'logError("%y", ex.arg."status-text");': [".arg.status-text"],
            'logError("%y", ex.arg{"code-verifier"});': [".arg{code-verifier}"],
            'logError("%y", ex.arg."status_code");': [],
            'logError("%y", ex.arg{"status_code"});': [],
            'logError("%s", ex.arg.typeCode());': [],
            'logError("%y", log_mask_value(ex.arg.body));': [],
            # subscripts of the exception
            'logError("%y", ex{"desc"});': ["ex{desc/arg}"],
            'logError("%y", ex{"err", "arg"});': ["ex{desc/arg}"],
            'logError("%y", ex."desc");': [".desc"],
            'logError("%y", ex.("desc"));': [".desc"],
            'logError("%y", ex.next);': [".next"],
            'logError("%y", ex."next");': [".next"],
            'logError("%y", ex.("next"));': [".next"],
            'logError("%y", ex{"next"});': ["ex{desc/arg}"],
            'logError("%s", log_get_masked_exception_string(ex.next));': [],
            'logError("%y", ex.("arg"));': [".arg"],
            'logError("%y", ex{"err", "type"});': [],
            # a hash or list literal with the value, and its keys
            'hash<auto> h = {"d": ex.desc}; logError("%y", h);': ["variable h with an unmasked exception value"],
            'hash<auto> h = {"d": ex.desc}; logError("%s", h.d);': ["variable h with an unmasked exception value"],
            'list<auto> l = (ex.err, ex.desc); logError("%s", l[1]);':
                ["variable l with an unmasked exception value"],
            # an alias of the exception
            'hash<auto> h = ex; logError("%s", h.desc);': [".desc"],
            'hash<auto> h = ex; logError("%y", h);': ["the exception"],
            # indirect log calls
            'call_function(\\logError, "%s", ex.desc);': [".desc"],
            'call_object_method(logger, "error", "%s", ex.desc);': [".desc"],
            'call_function(\\logError, "%s", log_get_masked_exception_desc(ex));': [],
        }
        # an exception hash of the type hash<auto>: named like one, or from getError()
        auto_cases = {
            'sub f(hash<auto> err) {\n    logError("%s: %s", err.err, err.desc);\n}\n': [".desc", ".err"],
            'sub f(object op) {\n    *hash<auto> h = op.getError();\n    logError("%s", h.desc);\n}\n': [".desc"],
            'sub f(hash<auto> err) {\n    logError("%s", log_get_masked_exception_desc(err));\n}\n': [],
            # a status code of the argument of an exception is not the argument
            'sub f(hash<auto> ex) {\n    logError("%d", ex.arg.status_code);\n}\n': [],
        }
        with tempfile.TemporaryDirectory() as tmp:
            for stmt, expected in cases.items():
                path = Path(tmp) / "t.qc"
                path.write_text("sub f() {\n    try {\n    } catch (hash<ExceptionInfo> ex) {\n        %s\n    }\n}\n"
                                % stmt)
                rv = scan(path)
                self.assertEqual(expected, rv[0][2] if rv else [], stmt)
            for src, expected in auto_cases.items():
                path = Path(tmp) / "t.qc"
                path.write_text(src)
                rv = scan(path)
                self.assertEqual(expected, rv[0][2] if rv else [], src)


if __name__ == "__main__":
    unittest.main()
