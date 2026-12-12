#!/usr/bin/env python3
"""Test skips must not be swallowed or rewritten by an enclosing catch, and catch-alls must not turn assertion
failures into skips (qore#9103).

QUnit reports a skipped test case by throwing ``TEST-SKIPPED-EXCEPTION`` and a failed assertion by throwing
``TEST-EXCEPTION`` (or ``TEST-FAILED-EXCEPTION``).  Two try/catch patterns silently corrupt test outcomes:

1. ``testSkip()``, a direct ``throw "TEST-SKIPPED-EXCEPTION", ...``, a known cross-file skip helper
   (``TestRun::failOrSkipConnect()``, ``TestRun::skipOrFail()``, ``LiveProvider::require()``,
   ``require_qcc_compiler()``), or a same-file helper that transitively calls one, inside a ``try`` block whose
   ``catch`` does not rethrow ``TEST-SKIPPED-EXCEPTION`` (unless the ``catch`` is a unit test with a top-level
   ``assertEq("TEST-SKIPPED-EXCEPTION", ex.err)`` statement and no skip or early exit reachable for
   ``TEST-SKIPPED-EXCEPTION``):
   the ``catch`` intercepts the skip and either silently swallows it or calls ``testSkip()`` again with a
   misleading reason (for example ``TEST-SKIPPED-EXCEPTION``).  Move ``testSkip()`` outside the ``try`` block,
   or rethrow ``TEST-SKIPPED-EXCEPTION`` before handling any other exception in ``catch``.

2. A ``try`` block containing QUnit assertions (``assert*()``, ``fail()``, ``testAssertion*()``) paired with
   a ``catch`` block that can reach ``testSkip()`` on an assertion failure (a catch-all with no ``rethrow``
   and no assertion on ``ex.err``, an unguarded top-level or ``else`` ``testSkip()``, a condition that does
   not filter ``ex`` at all, a negated ``ex.err != ...`` / ``ex.err !== ...`` / ``ex.err !~ ...`` /
   ``!(ex.err == ...)`` check, an ``ex.desc``-only filter, a ``get_exception_string(ex)`` filter, or a
   concatenated ``ex.err + ex.desc`` match—including single-argument function or zero-argument method wrappers
   such as ``trim(ex.desc)`` or ``ex.err.lwr()``—before ``testSkip()``).  Narrow the ``try`` block to the
   operation that checks the environment condition, or skip only on exact, named error conditions and
   ``rethrow`` everything else.

Known static-analysis limitations (not currently present in the repository):
- Cross-file skip helpers beyond the named list above (resolving arbitrary ``%requires``/``%include`` modules
  requires cross-file parsing).
- Qualified same-file static helper calls (``T::helper()``): matching ``\\w+::`` collides with unrelated
  identically named static methods on other classes (e.g., ``TestRunPrecondition.qtest``).
- Closures stored in ``code`` variables and invoked inside ``try`` (``code c = sub () { testSkip(...); };
  try { c(); }``), which require aliasing/dataflow analysis.
- Indirect ``throw`` through a variable, constant, or expression (``string e = "TEST-SKIPPED-EXCEPTION";
  throw e, ...``), which requires constant propagation / dataflow analysis.
- Local skip helpers called from ``catch`` (neither Rule 1 nor Rule 2 follows local helpers inside ``catch``),
  and assertions inside a helper called from ``try`` (Rule 2).
- Truthiness-only ``ex.arg`` conjuncts combined with ``ex.desc`` (e.g., ``ex.desc =~ /x/ && ex.arg``) or
  multi-argument formatting/slicing calls combining ``ex.err`` and ``ex.desc`` (e.g., ``sprintf(...)``,
  ``substr(ex.desc, ...)``): QUnit assertion exceptions populate ``ex.arg``, so truthiness alone does not
  exclude ``TEST-EXCEPTION``.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_qunit_assert_results as qar


ROOT = Path(__file__).resolve().parents[3]
QUNIT = ROOT / "qlib/QUnit.qm"

#: helper calls that skip (or fail-or-skip) the current test case
SKIP_HELPER_NAMES = ("testSkip", "failOrSkipConnect", "skipOrFail", "require_qcc_compiler")

#: fast substring pre-filter tokens for files that may contain skip calls or direct TEST-SKIPPED-EXCEPTION throws
SKIP_FAST_TOKENS = SKIP_HELPER_NAMES + ("LiveProvider", "TEST-SKIPPED-EXCEPTION")

#: optional receiver qualifier (self., t., TestRun::, ...) matching test_qunit_assert_results.py
QUALIFIER = r"(?<![\w.:\\])(?:(?:self|[A-Za-z_]\w*)\s*(?:\.|::)\s*)?"

SKIP_CALL_RE = re.compile(
    r"(?:"
    + QUALIFIER + r"\b(?:" + "|".join(SKIP_HELPER_NAMES) + r")\s*\("
    + r"|(?<![\w.:\\])(?:(?:[A-Za-z_]\w*\s*::\s*)|::)?\bLiveProvider\s*::\s*require\s*\()"
)
DIRECT_SKIP_THROW_RE = re.compile(r"(?<![\w.:\\])\bthrow\s+(['\"])TEST-SKIPPED-EXCEPTION\1")
RETHROW_RE = re.compile(r"(?<![\w.])\brethrow\b")
EARLY_EXIT_RE = re.compile(r"(?<![\w.])\b(?:return|continue|break)\b")
RETURN_RE = re.compile(r"(?<![\w.])\breturn\b")
LOOP_OR_SWITCH_HEADS = frozenset(("for", "foreach", "while", "do", "switch"))
TRY_RE = re.compile(r"(?<![\w.:])\btry\b")
SUB_RE = re.compile(r"(?<![\w.:])\bsub\b")

#: QUnit assertion/fail methods read dynamically from QUnit.qm plus fail/testAssertion*
EXTRA_ASSERT_NAMES = ("fail", "testAssertion", "testAssertionValue", "testNullAssertion")

#: compound statement keywords whose trailing '{ ... }' terminates the statement (unlike hash literals / indexing)
COMPOUND_HEAD_WORDS = frozenset((
    "if", "else", "for", "foreach", "while", "switch", "try", "catch",
    "on_exit", "on_success", "on_error", "synchronized", "sub",
))

#: keywords that cannot be local function/method definitions
DEF_KEYWORDS = frozenset((
    "if", "else", "for", "foreach", "while", "switch", "try", "catch", "do",
    "return", "throw", "rethrow", "delete", "remove", "push", "pop", "shift",
    "unshift", "splice", "background", "on_exit", "on_success", "on_error",
    "synchronized", "sub", "class", "namespace", "hashdecl", "const", "our",
    "my", "new", "map", "select", "foldl", "foldr", "exists", "elements",
    "keys", "chomp", "trim", "printf", "sprintf", "case", "default", "in",
    "constructor", "destructor", "copy", "where", "returns", "inherits",
))

#: matches candidate local function/method definition headers
LOCAL_DEF_RE = re.compile(
    r"(?:^|[;\n}])[\t ]*"
    r"(?:(?:public|private(?::(?:internal|hierarchy))?|static|synchronized|deprecated|abstract|final)\s+)*"
    r"(?:(?:sub\s+)|(?:[*]?[A-Za-z_][\w:<>,\s*]*?\s+))?"
    r"([A-Za-z_]\w*)\s*\(",
    re.MULTILINE,
)


def assertion_names(qunit_text):
    """Returns QUnit's assertion and failure method names."""
    return sorted(set(qar.assert_names(qunit_text)) | set(EXTRA_ASSERT_NAMES))


def build_assert_regex(names):
    """Compiles a regex matching calls to any QUnit assertion/fail method (bare or qualified)."""
    return re.compile(
        QUALIFIER + r"\b(?:" + "|".join(re.escape(n) for n in names) + r")\s*\("
    )


def test_sources():
    """Returns all Qore test files under examples/test/ and modules/*/test/."""
    files = [
        p for p in (ROOT / "examples/test").rglob("*")
        if p.suffix in qar.SOURCE_SUFFIXES and p.is_file()
    ]
    files += [
        p for p in (ROOT / "modules").glob("*/test/**/*")
        if p.suffix in qar.SOURCE_SUFFIXES and p.is_file()
    ]
    return sorted(files)


def _next_code(text, mask, pos, limit=None):
    end = len(text) if limit is None else limit
    while pos < end and (not mask[pos] or text[pos].isspace()):
        pos += 1
    return pos


def _find_matching(text, mask, start, open_ch, close_ch, limit=None):
    end = len(text) if limit is None else limit
    depth = 1
    i = start + 1
    while i < end and depth:
        if mask[i]:
            ch = text[i]
            if ch == open_ch:
                depth += 1
            elif ch == close_ch:
                depth -= 1
        i += 1
    return i - 1 if depth == 0 else -1


def _match_word(text, mask, pos, word, limit=None):
    end = len(text) if limit is None else limit
    wlen = len(word)
    if pos + wlen > end or not text.startswith(word, pos):
        return False
    for k in range(pos, pos + wlen):
        if not mask[k]:
            return False
    if pos > 0 and mask[pos - 1] and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
        return False
    if pos + wlen < end and mask[pos + wlen] and (text[pos + wlen].isalnum() or text[pos + wlen] == "_"):
        return False
    return True


def _leading_word(text, mask, pos, limit):
    """Returns the identifier starting at pos (if any) in code."""
    if pos >= limit or not mask[pos] or not (text[pos].isalpha() or text[pos] == "_"):
        return ""
    k = pos + 1
    while k < limit and mask[k] and (text[k].isalnum() or text[k] == "_"):
        k += 1
    return text[pos:k]


def _parse_stmt_end(text, mask, pos, limit):
    """Returns (body_start, body_end, next_pos) for a braced block or single statement.

    Braced blocks return the interior span; single statements return the full statement span.
    Only compound control statements terminate on a depth-0 '{ ... }' block; hash indexing
    (`h{"a"} = ...;`), hash literals (`hash h = {"a": 1};`), and `do { ... } while (...);`
    continue until their terminating ';'.
    """
    pos = _next_code(text, mask, pos, limit)
    if pos >= limit:
        return None
    if text[pos] == "{":
        close = _find_matching(text, mask, pos, "{", "}", limit)
        if close < 0:
            return None
        return (pos + 1, close, close + 1)

    head = _leading_word(text, mask, pos, limit)
    is_compound = head in COMPOUND_HEAD_WORDS
    pdepth = 0
    bdepth = 0
    k = pos
    while k < limit:
        if mask[k]:
            ch = text[k]
            if ch == "(":
                pdepth += 1
            elif ch == ")":
                pdepth = max(0, pdepth - 1)
            elif ch == "[":
                bdepth += 1
            elif ch == "]":
                bdepth = max(0, bdepth - 1)
            elif ch == "{":
                close = _find_matching(text, mask, k, "{", "}", limit)
                if close < 0:
                    return None
                k = close + 1
                if is_compound and pdepth == 0 and bdepth == 0:
                    return (pos, k, k)
                continue
            elif ch == ";" and pdepth == 0 and bdepth == 0:
                return (pos, k + 1, k + 1)
        k += 1
    return (pos, limit, limit)


def _masked_slice(text, mask, a, b):
    """Returns text[a:b] with non-code bytes (strings, regexes, comments) blanked to spaces."""
    return "".join(
        text[k] if mask[k] else ("\n" if text[k] == "\n" else " ")
        for k in range(a, b)
    )


def _strip_comments_only(text, mask, a, b):
    """Returns text[a:b] with comments replaced by spaces, preserving strings and regex literals."""
    out = []
    i = a
    while i < b:
        if mask[i]:
            out.append(text[i])
            i += 1
            continue
        # Non-code run: either a comment (# or /*) or a string/regex literal
        j = i
        while j < b and not mask[j]:
            j += 1
        chunk = text[i:j]
        if chunk.startswith("#") or chunk.startswith("/*"):
            out.append(" " * len(chunk))
        else:
            out.append(chunk)
        i = j
    return "".join(out)


def _extract_catch_var(param_code):
    """Extracts the exception variable name from a catch (...) header, or None for catch ()."""
    cleaned = param_code.strip()
    if not cleaned:
        return None
    m = re.search(r"([A-Za-z_]\w*)\s*$", cleaned)
    return m.group(1) if m else None


def find_try_catches(text, mask):
    """Yields dicts describing every try/catch pair in text."""
    n = len(text)
    for m in TRY_RE.finditer(text):
        if not mask[m.start()]:
            continue
        try_span = _parse_stmt_end(text, mask, m.end(), n)
        if not try_span:
            continue
        tb_start, tb_end, after_try = try_span
        cw = _next_code(text, mask, after_try, n)
        if not _match_word(text, mask, cw, "catch", n):
            continue
        op = _next_code(text, mask, cw + 5, n)
        if op >= n or text[op] != "(":
            continue
        cp = _find_matching(text, mask, op, "(", ")", n)
        if cp < 0:
            continue
        catch_span = _parse_stmt_end(text, mask, cp + 1, n)
        if not catch_span:
            continue
        cb_start, cb_end, _ = catch_span
        param_code = _masked_slice(text, mask, op + 1, cp)
        yield {
            "line": text.count("\n", 0, m.start()) + 1,
            "try_span": (tb_start, tb_end),
            "catch_span": (cb_start, cb_end),
            "catch_var": _extract_catch_var(param_code),
        }


def _strip_nested_try_catches(text, mask, a, b):
    """Returns a copy of mask with nested try/catch spans inside [a, b) zeroed out."""
    local = bytearray(mask[a:b])
    sub = text[a:b]
    for m in TRY_RE.finditer(sub):
        if not local[m.start()]:
            continue
        try_span = _parse_stmt_end(sub, local, m.end(), len(sub))
        if not try_span:
            continue
        _, _, after_try = try_span
        cw = _next_code(sub, local, after_try, len(sub))
        if not _match_word(sub, local, cw, "catch", len(sub)):
            continue
        op = _next_code(sub, local, cw + 5, len(sub))
        if op >= len(sub) or sub[op] != "(":
            continue
        cp = _find_matching(sub, local, op, "(", ")", len(sub))
        if cp < 0:
            continue
        catch_span = _parse_stmt_end(sub, local, cp + 1, len(sub))
        if not catch_span:
            continue
        _, _, after_catch = catch_span
        for k in range(m.start(), after_catch):
            local[k] = 0
    return local


def _parse_top_level_statements(sub, local_mask):
    """Splits a block body into top-level ('if_chain', branches) and ('stmt', (a, b)) items."""
    items = []
    n = len(sub)
    pos = _next_code(sub, local_mask, 0, n)
    while pos < n:
        if _match_word(sub, local_mask, pos, "if", n):
            branches = []
            cur = pos
            while True:
                op = _next_code(sub, local_mask, cur + 2, n)
                if op >= n or sub[op] != "(":
                    break
                cp = _find_matching(sub, local_mask, op, "(", ")", n)
                if cp < 0:
                    break
                body_span = _parse_stmt_end(sub, local_mask, cp + 1, n)
                if not body_span:
                    break
                b_start, b_end, after_body = body_span
                branches.append(((op + 1, cp), (b_start, b_end)))
                nxt = _next_code(sub, local_mask, after_body, n)
                if _match_word(sub, local_mask, nxt, "else", n):
                    after_else = _next_code(sub, local_mask, nxt + 4, n)
                    if _match_word(sub, local_mask, after_else, "if", n):
                        cur = after_else
                        continue
                    else_span = _parse_stmt_end(sub, local_mask, after_else, n)
                    if else_span:
                        eb_start, eb_end, after_else_body = else_span
                        branches.append((None, (eb_start, eb_end)))
                        pos = _next_code(sub, local_mask, after_else_body, n)
                    else:
                        pos = after_else
                    break
                pos = nxt
                break
            if branches:
                items.append(("if_chain", branches))
                continue
        span = _parse_stmt_end(sub, local_mask, pos, n)
        if not span:
            break
        s_start, s_end, next_pos = span
        items.append(("stmt", (s_start, s_end)))
        pos = _next_code(sub, local_mask, next_pos, n)
    return items


def _split_top_level_op(expr, mask, op):
    """Splits expr on binary operator `op` ('||' or '&&') at top-level paren/bracket depth."""
    parts = []
    depth = 0
    start = 0
    i = 0
    n = len(expr)
    oplen = len(op)
    while i < n:
        if mask[i]:
            ch = expr[i]
            if ch in "([":
                depth += 1
            elif ch in ")]":
                depth = max(0, depth - 1)
            elif depth == 0 and expr.startswith(op, i) and all(mask[i + k] for k in range(oplen)):
                parts.append((start, i))
                i += oplen
                start = i
                continue
        i += 1
    parts.append((start, n))
    return parts


def _strip_outer_parens(expr, mask, a, b):
    """Strips redundant outer parentheses and whitespace/comments around expr[a:b]."""
    while True:
        while a < b:
            if expr[a].isspace():
                a += 1
            elif not mask[a] and (expr.startswith("#", a) or expr.startswith("/*", a)):
                while a < b and not mask[a]:
                    a += 1
            else:
                break
        while b > a:
            if expr[b - 1].isspace():
                b -= 1
            elif not mask[b - 1]:
                j = b - 1
                while j > a and not mask[j - 1]:
                    j -= 1
                if expr.startswith("#", j) or expr.startswith("/*", j):
                    b = j
                else:
                    break
            else:
                break
        if a < b and mask[a] and expr[a] == "(":
            close = _find_matching(expr, mask, a, "(", ")", b)
            if close == b - 1:
                a += 1
                b -= 1
                continue
        return a, b


def _parse_regex_literal(raw):
    """Extracts (pattern, flags) from a simple /.../flags regex literal, or None."""
    m = re.fullmatch(r"/((?:\\.|[^/\\])*)/([A-Za-z]*)", raw)
    if not m:
        return None
    flags = re.IGNORECASE if "i" in m.group(2) else 0
    return m.group(1), flags


def _strip_uninvoked_closures(text, mask, a, b):
    """Returns a copy of mask[a:b] with uninvoked anonymous closure bodies (`sub (...) { ... }`) zeroed out."""
    sub_txt = text[a:b]
    local = bytearray(mask[a:b])
    if "sub" not in sub_txt:
        return local
    n = len(sub_txt)
    for m in SUB_RE.finditer(sub_txt):
        if not local[m.start()]:
            continue
        p = _next_code(sub_txt, local, m.end(), n)
        if p >= n:
            continue
        if sub_txt[p] == "(":
            cp = _find_matching(sub_txt, local, p, "(", ")", n)
            if cp < 0:
                continue
            ob = _next_code(sub_txt, local, cp + 1, n)
            if _match_word(sub_txt, local, ob, "returns", n):
                k = ob + 7
                while k < n and not (local[k] and sub_txt[k] in "{;"):
                    k += 1
                ob = k
        elif sub_txt[p] == "{":
            ob = p
        else:
            continue
        if ob >= n or sub_txt[ob] != "{":
            continue
        cb = _find_matching(sub_txt, local, ob, "{", "}", n)
        if cb < 0:
            continue
        # Keep immediately invoked closures (`sub () { ... }()`); only strip deferred closures.
        after = _next_code(sub_txt, local, cb + 1, n)
        if after < n and sub_txt[after] == "(":
            continue
        for k in range(ob + 1, cb):
            local[k] = 0
    return local


def _find_local_defs(text, mask):
    """Returns a list of (name, body_start, body_end, param_names) for local function/method definitions."""
    defs = []
    n = len(text)
    for m in LOCAL_DEF_RE.finditer(text):
        name_start = m.start(1)
        if not mask[name_start]:
            continue
        name = m.group(1)
        if name in DEF_KEYWORDS:
            continue
        op = m.end() - 1
        cp = _find_matching(text, mask, op, "(", ")", n)
        if cp < 0:
            continue
        nxt = _next_code(text, mask, cp + 1, n)
        if _match_word(text, mask, nxt, "returns", n):
            k = nxt + 7
            while k < n and not (mask[k] and text[k] in "{;"):
                k += 1
            nxt = k
        if nxt < n and text[nxt] == "{":
            close = _find_matching(text, mask, nxt, "{", "}", n)
            if close > nxt:
                pcode = _masked_slice(text, mask, op + 1, cp)
                params = frozenset(
                    pm.group(1)
                    for part in pcode.split(",")
                    for pm in (re.search(r"\b([A-Za-z_]\w*)\s*(?:=.*)?$", part.strip()),)
                    if pm
                )
                defs.append((name, nxt + 1, close, params))
    return defs


def _has_direct_skip_throw(raw_text, local_mask):
    """True when raw_text contains an active `throw "TEST-SKIPPED-EXCEPTION"` statement (not in comments/strings/closures)."""
    if "TEST-SKIPPED-EXCEPTION" not in raw_text:
        return False
    cleaned = _strip_comments_only(raw_text, local_mask, 0, len(raw_text))
    for m in DIRECT_SKIP_THROW_RE.finditer(cleaned):
        if local_mask[m.start()]:
            return True
    return False


def _has_skip_action(raw_text, local_mask, code=None):
    """True when raw_text/local_mask performs a skip call or direct `throw "TEST-SKIPPED-EXCEPTION"`."""
    if code is None:
        code = _masked_slice(raw_text, local_mask, 0, len(raw_text))
    return bool(SKIP_CALL_RE.search(code)) or _has_direct_skip_throw(raw_text, local_mask)


def _find_local_skip_helpers(text, mask):
    """Returns (skip_helper_names, defs) for local functions/methods that transitively call testSkip()."""
    defs = _find_local_defs(text, mask)
    if not defs:
        return set(), defs
    by_name = {}
    for name, a, b, _ in defs:
        by_name.setdefault(name, []).append((a, b))

    # Cache closure-stripped (mask, code) only for definitions that might reference a skip or helper name
    body_cache = {}
    skip_helpers = set()
    changed = True
    while changed:
        changed = False
        candidates = SKIP_FAST_TOKENS + tuple(sorted(skip_helpers))
        helper_re = None
        if skip_helpers:
            helper_re = re.compile(
                r"(?<![\w.:\\])(?:self\s*\.\s*)?\b(?:"
                + "|".join(re.escape(h) for h in sorted(skip_helpers))
                + r")\s*\("
            )
        for name, spans in by_name.items():
            if name in skip_helpers:
                continue
            for span in spans:
                a, b = span
                raw_body = text[a:b]
                if not any(tok in raw_body for tok in candidates):
                    continue
                cached = body_cache.get(span)
                if cached is None:
                    bmask = _strip_uninvoked_closures(text, mask, a, b)
                    code = _masked_slice(raw_body, bmask, 0, b - a)
                    cached = (bmask, code)
                    body_cache[span] = cached
                bmask, code = cached
                if (
                    SKIP_CALL_RE.search(code)
                    or _has_direct_skip_throw(raw_body, bmask)
                    or (helper_re and helper_re.search(code))
                ):
                    skip_helpers.add(name)
                    changed = True
                    break
    return skip_helpers, defs


def _enclosing_param_names(defs, pos):
    """Returns parameter names of any local function/method enclosing character offset `pos`."""
    names = set()
    for _, a, b, params in defs:
        if a <= pos <= b:
            names.update(params)
    return names


def _cond_guarantees_err(sub, local_mask, cond_span, catch_var, target_err):
    """True when cond_span is guaranteed to evaluate True for `catch_var.err == target_err`."""
    if not catch_var or not cond_span:
        return False
    a, b = _strip_outer_parens(sub, local_mask, cond_span[0], cond_span[1])
    expr = sub[a:b]
    emask = local_mask[a:b]
    v = re.escape(catch_var)
    t = re.escape(target_err)

    or_parts = _split_top_level_op(expr, emask, "||")
    if len(or_parts) > 1:
        return any(_cond_guarantees_err(expr, emask, part, catch_var, target_err) for part in or_parts)

    and_parts = _split_top_level_op(expr, emask, "&&")
    if len(and_parts) > 1:
        return all(_cond_guarantees_err(expr, emask, part, catch_var, target_err) for part in and_parts)

    # Unary negation: !(X) guarantees target_err iff X is guaranteed False for target_err
    if len(expr) >= 2 and emask[0] and expr[0] == "!" and expr[1] not in ("=", "~"):
        return _cond_is_exact_other_err(expr, emask, (1, len(expr)), catch_var, target_err)

    raw = _strip_comments_only(expr, emask, 0, len(expr)).strip()
    # Direct equality (== or ===): ex.err == "TEST-SKIPPED-EXCEPTION" (or reversed)
    if re.fullmatch(rf"{v}\.err\s*===?\s*['\"]{t}['\"]", raw) or re.fullmatch(
        rf"['\"]{t}['\"]\s*===?\s*{v}\.err", raw
    ):
        return True
    # Positive regex match on ex.err
    m_re = re.fullmatch(rf"{v}\.err\s*=~\s*(/.*)", raw)
    if m_re:
        parsed = _parse_regex_literal(m_re.group(1).strip())
        if parsed:
            pat, flags = parsed
            try:
                if re.search(pat, target_err, flags):
                    return True
            except re.error:
                pass
    # Negative regex match on ex.err: ex.err !~ /.../
    m_nre = re.fullmatch(rf"{v}\.err\s*!~\s*(/.*)", raw)
    if m_nre:
        parsed = _parse_regex_literal(m_nre.group(1).strip())
        if parsed:
            pat, flags = parsed
            try:
                if not re.search(pat, target_err, flags):
                    return True
            except re.error:
                pass
    # Allow-list inequality (!= or !==): ex.err != "OTHER-ERR" where "OTHER-ERR" != target_err
    m_neq = re.fullmatch(rf"{v}\.err\s*!==?\s*(['\"])([^'\"]+)\1", raw) or re.fullmatch(
        rf"(['\"])([^'\"]+)\1\s*!==?\s*{v}\.err", raw
    )
    if m_neq and m_neq.group(2) != target_err:
        return True
    return False


def _cond_is_exact_other_err(sub, local_mask, cond_span, catch_var, target_err):
    """True when cond_span is guaranteed to evaluate False for `catch_var.err == target_err`."""
    if not catch_var or not cond_span:
        return False
    a, b = _strip_outer_parens(sub, local_mask, cond_span[0], cond_span[1])
    expr = sub[a:b]
    emask = local_mask[a:b]
    v = re.escape(catch_var)

    or_parts = _split_top_level_op(expr, emask, "||")
    if len(or_parts) > 1:
        return all(_cond_is_exact_other_err(expr, emask, part, catch_var, target_err) for part in or_parts)

    and_parts = _split_top_level_op(expr, emask, "&&")
    if len(and_parts) > 1:
        return any(_cond_is_exact_other_err(expr, emask, part, catch_var, target_err) for part in and_parts)

    # Unary negation: !(X) is guaranteed False for target_err iff X guarantees target_err
    if len(expr) >= 2 and emask[0] and expr[0] == "!" and expr[1] not in ("=", "~"):
        return _cond_guarantees_err(expr, emask, (1, len(expr)), catch_var, target_err)

    raw = _strip_comments_only(expr, emask, 0, len(expr)).strip()
    m_eq = re.fullmatch(rf"{v}\.err\s*===?\s*(['\"])([^'\"]+)\1", raw) or re.fullmatch(
        rf"(['\"])([^'\"]+)\1\s*===?\s*{v}\.err", raw
    )
    if m_eq and m_eq.group(2) != target_err:
        return True
    m_neq = re.fullmatch(rf"{v}\.err\s*!==?\s*(['\"])([^'\"]+)\1", raw) or re.fullmatch(
        rf"(['\"])([^'\"]+)\1\s*!==?\s*{v}\.err", raw
    )
    if m_neq and m_neq.group(2) == target_err:
        return True
    m_re = re.fullmatch(rf"{v}\.err\s*=~\s*(/.*)", raw)
    if m_re:
        parsed = _parse_regex_literal(m_re.group(1).strip())
        if parsed:
            pat, flags = parsed
            try:
                if not re.search(pat, target_err, flags):
                    return True
            except re.error:
                pass
    m_nre = re.fullmatch(rf"{v}\.err\s*!~\s*(/.*)", raw)
    if m_nre:
        parsed = _parse_regex_literal(m_nre.group(1).strip())
        if parsed:
            pat, flags = parsed
            try:
                if re.search(pat, target_err, flags):
                    return True
            except re.error:
                pass
    return False


def _field_term_pat(v, field):
    """Regex matching `ex.<field>` with optional zero-arg method calls and up to two single-arg function wrappers."""
    meth = r"(?:\s*\.\s*[A-Za-z_]\w*\s*\(\s*\))*"
    core = rf"(?<![\w.])\b{v}\.{field}\b{meth}"
    fn = r"(?<![\w.:])(?:::\s*)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*\s*\(\s*"
    w1 = rf"{fn}{core}\s*\){meth}"
    w2 = rf"{fn}{w1}\s*\){meth}"
    return rf"(?:{w2}|{w1}|{core})"


def _is_desc_only_filter(code, catch_var):
    """True when `code` filters only on `catch_var.desc`, `get_exception_string(catch_var)`, or concatenated err+desc."""
    if not catch_var:
        return False
    v = re.escape(catch_var)
    err_term = _field_term_pat(v, "err")
    desc_term = _field_term_pat(v, "desc")
    # Concatenating ex.err and ex.desc (including single-arg function or zero-arg method wrappers such as
    # `(ex.err + ": " + trim(ex.desc)) =~ /timeout/`) matches TEST-EXCEPTION text; strip such concatenations
    # alongside ex.desc and get_exception_string(ex) so separate ex.err guards still protect.
    err_desc_re = re.compile(
        rf"(?:{err_term}\s*\+[^&|,?:;=!~()]*{desc_term}|{desc_term}\s*\+[^&|,?:;=!~()]*{err_term})"
    )
    desc_re = re.compile(rf"(?<![\w.])\b{v}\.desc\b")
    ex_str_re = re.compile(rf"(?<![\w.])\bget_exception_string\s*\(\s*{v}\s*\)")
    if not err_desc_re.search(code) and not desc_re.search(code) and not ex_str_re.search(code):
        return False
    without_text = ex_str_re.sub("", desc_re.sub("", err_desc_re.sub("", code)))
    return not re.search(rf"(?<![\w.])\b{v}\b", without_text)


def _cond_allows_test_exception_skip(sub, local_mask, cond_span, catch_var):
    """True when a skip-guard condition can accept TEST-EXCEPTION (unfiltered, negated !=/!==/!~/!(...), or desc-only)."""
    if not cond_span:
        return True
    a, b = _strip_outer_parens(sub, local_mask, cond_span[0], cond_span[1])
    expr = sub[a:b]
    emask = local_mask[a:b]
    code = _masked_slice(expr, emask, 0, len(expr))

    # If the condition does not even inspect the caught exception variable (or catch has no var),
    # it cannot distinguish TEST-EXCEPTION from an environment error.
    if not catch_var or not re.search(rf"(?<![\w.])\b{re.escape(catch_var)}\b", code):
        return True

    # If ANY top-level OR disjunct accepts TEST-EXCEPTION, the condition accepts TEST-EXCEPTION.
    or_parts = _split_top_level_op(expr, emask, "||")
    if len(or_parts) > 1:
        return any(_cond_allows_test_exception_skip(expr, emask, part, catch_var) for part in or_parts)

    # For top-level AND conjuncts: the conjunction can accept TEST-EXCEPTION iff every conjunct can.
    and_parts = _split_top_level_op(expr, emask, "&&")
    if len(and_parts) > 1:
        return all(_cond_allows_test_exception_skip(expr, emask, part, catch_var) for part in and_parts)

    if _cond_guarantees_err(expr, emask, (0, len(expr)), catch_var, "TEST-EXCEPTION"):
        return True
    return _is_desc_only_filter(code, catch_var)


def _is_rethrow_stmt(code, catch_var=None):
    """True when statement code unconditionally rethrows the caught exception (`rethrow;` or `throw ex.err, ...;`)."""
    if re.match(r"^\s*rethrow\s*;", code):
        return True
    if catch_var and re.match(rf"^\s*throw\s+{re.escape(catch_var)}\.err(?:\s*[,;])", code):
        return True
    return False


def _has_rethrow(code, catch_var=None):
    """True when code contains `rethrow` or an explicit `throw <catch_var>.err`."""
    if RETHROW_RE.search(code):
        return True
    if catch_var and re.search(rf"(?<![\w.])\bthrow\s+{re.escape(catch_var)}\.err(?:\s*[,;])", code):
        return True
    return False


def _stmt_has_catch_exit(sub, local_mask, span):
    """True when a statement can exit the enclosing catch block without rethrowing (loop-local break/continue ignored)."""
    code = _masked_slice(sub, local_mask, span[0], span[1])
    head = _leading_word(sub, local_mask, _next_code(sub, local_mask, span[0], span[1]), span[1])
    if head in LOOP_OR_SWITCH_HEADS:
        return bool(RETURN_RE.search(code))
    return bool(EARLY_EXIT_RE.search(code))


def _body_unconditionally_rethrows(sub, local_mask, body_span, catch_var=None):
    """True if body_span has a top-level `rethrow;` / `throw ex.err` before any skip call or early exit."""
    b_start, b_end = body_span
    body_sub = sub[b_start:b_end]
    body_mask = local_mask[b_start:b_end]
    for kind, data in _parse_top_level_statements(body_sub, body_mask):
        if kind == "stmt":
            raw_s = body_sub[data[0]:data[1]]
            mask_s = body_mask[data[0]:data[1]]
            code = _masked_slice(raw_s, mask_s, 0, len(raw_s))
            if _has_skip_action(raw_s, mask_s, code) or _stmt_has_catch_exit(body_sub, body_mask, data):
                return False
            if _is_rethrow_stmt(code, catch_var):
                return True
        else:
            for _, br_span in data:
                raw_b = body_sub[br_span[0]:br_span[1]]
                mask_b = body_mask[br_span[0]:br_span[1]]
                code = _masked_slice(raw_b, mask_b, 0, len(raw_b))
                if _has_skip_action(raw_b, mask_b, code) or EARLY_EXIT_RE.search(code):
                    return False
    return False


def _stmt_is_unconditional_rethrow(sub, local_mask, span, catch_var=None):
    code = _masked_slice(sub, local_mask, span[0], span[1])
    return _is_rethrow_stmt(code, catch_var)


def _stmt_asserts_skip_exception(sub, local_mask, span, catch_var):
    """True when a top-level statement is a direct `assertEq` asserting `catch_var.err == "TEST-SKIPPED-EXCEPTION"`."""
    if not catch_var:
        return False
    raw = _strip_comments_only(sub, local_mask, span[0], span[1])
    if "TEST-SKIPPED-EXCEPTION" not in raw:
        return False
    v = re.escape(catch_var)
    pat = (
        r"^\s*("
        + QUALIFIER
        + r"\bassertEq\s*\(\s*(?:"
        + r"(['\"])TEST-SKIPPED-EXCEPTION\2\s*,\s*"
        + rf"{v}\.err\s*[,)]"
        + r"|"
        + rf"{v}\.err\s*,\s*"
        + r"(['\"])TEST-SKIPPED-EXCEPTION\3\s*[,)]"
        + r"))"
    )
    m = re.match(pat, raw)
    return bool(m and local_mask[span[0] + m.start(1)])


def _stmt_asserts_catch_err(sub, local_mask, span, catch_var, assert_re):
    """True when a statement asserts on `catch_var.err` (or fails unconditionally), rejecting TEST-EXCEPTION."""
    code = _masked_slice(sub, local_mask, span[0], span[1])
    if not assert_re.search(code):
        return False
    if re.search(QUALIFIER + r"\bfail\s*\(", code) or re.search(
        QUALIFIER + r"\bassertTrue\s*\(\s*False\b", code
    ):
        return True
    # Vacuous assertTrue(True, ...) never filters out TEST-EXCEPTION even if ex.err is in its message.
    if re.search(QUALIFIER + r"\bassertTrue\s*\(\s*True\b", code):
        return False
    if catch_var and re.search(rf"(?<![\w.])\b{re.escape(catch_var)}\.err\b", code):
        return True
    return False


def _catch_has_meaningful_assert(catch_sub, local_mask, catch_var, assert_re):
    """True when catch contains a non-vacuous assertion on catch_var.err or an unconditional failure."""
    for kind, data in _parse_top_level_statements(catch_sub, local_mask):
        if kind == "stmt":
            if _stmt_asserts_catch_err(catch_sub, local_mask, data, catch_var, assert_re):
                return True
        else:
            for _, br_span in data:
                if _stmt_asserts_catch_err(catch_sub, local_mask, br_span, catch_var, assert_re):
                    return True
    return False


def check_skip_in_try(text, mask, tc, local_helper_re=None, defs=()):
    """Rule 1: flags testSkip()/skip-helper (direct or local) inside try whose catch does not rethrow TEST-SKIPPED-EXCEPTION."""
    tb_start, tb_end = tc["try_span"]
    try_raw = text[tb_start:tb_end]
    try_mask = _strip_uninvoked_closures(text, mask, tb_start, tb_end)
    try_code = _masked_slice(try_raw, try_mask, 0, tb_end - tb_start)

    called_helper = None
    direct_throw = False
    if not SKIP_CALL_RE.search(try_code):
        if _has_direct_skip_throw(try_raw, try_mask):
            direct_throw = True
        else:
            if not local_helper_re:
                return None
            params = _enclosing_param_names(defs, tb_start) if defs else set()
            for hm in local_helper_re.finditer(try_code):
                if hm.group(1) not in params:
                    called_helper = hm.group(1)
                    break
            if not called_helper:
                return None

    cb_start, cb_end = tc["catch_span"]
    catch_sub = text[cb_start:cb_end]
    local_mask = _strip_nested_try_catches(text, mask, cb_start, cb_end)
    catch_var = tc["catch_var"]

    if direct_throw:
        subject = 'throw "TEST-SKIPPED-EXCEPTION"'
    elif called_helper:
        subject = f"skip helper {called_helper}()"
    else:
        subject = "testSkip()"

    asserted_skip = False
    for kind, data in _parse_top_level_statements(catch_sub, local_mask):
        if kind == "stmt":
            if _stmt_is_unconditional_rethrow(catch_sub, local_mask, data, catch_var):
                return None
            raw_s = catch_sub[data[0]:data[1]]
            mask_s = local_mask[data[0]:data[1]]
            code = _masked_slice(raw_s, mask_s, 0, len(raw_s))
            if _has_skip_action(raw_s, mask_s, code) or _stmt_has_catch_exit(catch_sub, local_mask, data):
                return (
                    tc["line"],
                    "testSkip-in-try",
                    f"{subject} inside try block is intercepted by catch before rethrowing TEST-SKIPPED-EXCEPTION",
                )
            if _stmt_asserts_skip_exception(catch_sub, local_mask, data, catch_var):
                asserted_skip = True
        else:
            # Walk if / else-if / else branches in order: if every earlier branch provably does not match
            # TEST-SKIPPED-EXCEPTION, a later `else if (ex.err == "TEST-SKIPPED-EXCEPTION") { rethrow; }`
            # or `else { rethrow; }` still guarantees rethrowing TEST-SKIPPED-EXCEPTION.
            can_reach_later = True
            for cond_span, br_span in data:
                if can_reach_later and (
                    cond_span is None
                    or _cond_guarantees_err(
                        catch_sub, local_mask, cond_span, catch_var, "TEST-SKIPPED-EXCEPTION"
                    )
                ) and _body_unconditionally_rethrows(catch_sub, local_mask, br_span, catch_var):
                    return None
                raw_b = catch_sub[br_span[0]:br_span[1]]
                mask_b = local_mask[br_span[0]:br_span[1]]
                br_code = _masked_slice(raw_b, mask_b, 0, len(raw_b))
                if not _cond_is_exact_other_err(
                    catch_sub, local_mask, cond_span, catch_var, "TEST-SKIPPED-EXCEPTION"
                ):
                    can_reach_later = False
                    if _has_skip_action(raw_b, mask_b, br_code) or EARLY_EXIT_RE.search(br_code):
                        return (
                            tc["line"],
                            "testSkip-in-try",
                            f"{subject} inside try block is intercepted by catch before rethrowing "
                            "TEST-SKIPPED-EXCEPTION",
                        )

    if asserted_skip:
        return None
    return (
        tc["line"],
        "testSkip-in-try",
        f"{subject} inside try block is swallowed by catch without rethrowing TEST-SKIPPED-EXCEPTION",
    )


def _check_assert_catch_stmts(sub, local_mask, catch_var, assert_re, line):
    """Recursively checks statements in a catch block for paths turning TEST-EXCEPTION into a skip."""
    for kind, data in _parse_top_level_statements(sub, local_mask):
        if kind == "stmt":
            if _stmt_is_unconditional_rethrow(sub, local_mask, data, catch_var):
                return None
            if _stmt_asserts_catch_err(sub, local_mask, data, catch_var, assert_re):
                return None
            raw_s = sub[data[0]:data[1]]
            mask_s = local_mask[data[0]:data[1]]
            code = _masked_slice(raw_s, mask_s, 0, len(raw_s))
            if _has_skip_action(raw_s, mask_s, code):
                return (
                    line,
                    "assert-to-skip",
                    "catch block reaches unconditional testSkip() around assertions without rethrowing "
                    "TEST-EXCEPTION",
                )
        else:
            can_reach_later = True
            for cond_span, br_span in data:
                if can_reach_later and (
                    cond_span is None
                    or _cond_guarantees_err(sub, local_mask, cond_span, catch_var, "TEST-EXCEPTION")
                ) and _body_unconditionally_rethrows(sub, local_mask, br_span, catch_var):
                    return None

                br_sub = sub[br_span[0]:br_span[1]]
                br_mask = local_mask[br_span[0]:br_span[1]]
                br_code = _masked_slice(br_sub, br_mask, 0, len(br_sub))
                if _has_skip_action(br_sub, br_mask, br_code):
                    if cond_span is None:
                        return (
                            line,
                            "assert-to-skip",
                            "else branch in catch around assertions turns assertion failures into a skip",
                        )
                    if _cond_allows_test_exception_skip(sub, local_mask, cond_span, catch_var):
                        # If the branch itself has an inner if/rethrow filtering TEST-EXCEPTION before
                        # reaching testSkip(), recurse; otherwise flag directly.
                        if _has_rethrow(br_code, catch_var):
                            nested = _check_assert_catch_stmts(br_sub, br_mask, catch_var, assert_re, line)
                            if nested:
                                return nested
                        else:
                            return (
                                line,
                                "assert-to-skip",
                                "catch condition around assertions can match TEST-EXCEPTION and turn it "
                                "into a skip",
                            )
                if not _cond_is_exact_other_err(sub, local_mask, cond_span, catch_var, "TEST-EXCEPTION"):
                    can_reach_later = False
    return None


def check_assert_to_skip(text, mask, tc, assert_re):
    """Rule 2: flags a try block with assertions whose catch can turn assertion failures into testSkip()."""
    tb_start, tb_end = tc["try_span"]
    try_mask = _strip_uninvoked_closures(text, mask, tb_start, tb_end)
    try_code = _masked_slice(text[tb_start:tb_end], try_mask, 0, tb_end - tb_start)
    if not assert_re.search(try_code):
        return None

    cb_start, cb_end = tc["catch_span"]
    catch_sub = text[cb_start:cb_end]
    local_mask = _strip_nested_try_catches(text, mask, cb_start, cb_end)
    outer_catch_code = _masked_slice(catch_sub, local_mask, 0, len(catch_sub))
    if not _has_skip_action(catch_sub, local_mask, outer_catch_code):
        return None

    catch_var = tc["catch_var"]

    # If catch has neither rethrow nor a meaningful assertion on ex.err, it is a catch-all skip.
    if not _has_rethrow(outer_catch_code, catch_var) and not _catch_has_meaningful_assert(
        catch_sub, local_mask, catch_var, assert_re
    ):
        return (
            tc["line"],
            "assert-to-skip",
            "catch block turns assertion failures from try block into a skip (no rethrow or assertion on ex.err)",
        )

    return _check_assert_catch_stmts(catch_sub, local_mask, catch_var, assert_re, tc["line"])


def find_violations(text, assert_re):
    """Returns a list of (line, kind, message) violations found in Qore source text."""
    if "try" not in text:
        return []
    if not any(tok in text for tok in SKIP_FAST_TOKENS):
        return []
    mask = qar.code_mask(text)
    local_helpers, defs = _find_local_skip_helpers(text, mask)
    local_helper_re = None
    if local_helpers:
        local_helper_re = re.compile(
            r"(?<![\w.:\\])(?:self\s*\.\s*)?\b("
            + "|".join(re.escape(h) for h in sorted(local_helpers))
            + r")\s*\("
        )
    violations = []
    for tc in find_try_catches(text, mask):
        v1 = check_skip_in_try(text, mask, tc, local_helper_re, defs)
        if v1:
            violations.append(v1)
        v2 = check_assert_to_skip(text, mask, tc, assert_re)
        if v2:
            violations.append(v2)
    return violations


class SkipInCatchTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.assert_names = assertion_names(QUNIT.read_text())
        cls.assert_re = build_assert_regex(cls.assert_names)

    def check(self, source):
        return find_violations(source, self.assert_re)

    # --- Unit tests: Rule 1 (testSkip inside try) ---

    def test_flags_test_skip_in_try_with_reskip_catch(self):
        src = """
        try {
            if (!ok) {
                testSkip("real reason");
            }
        } catch (hash<ExceptionInfo> ex) {
            testSkip("wrong reason: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_qualified_self_test_skip_in_try(self):
        src = """
        try {
            self.testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            self.testSkip("wrong reason: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_skip_helper_inside_try(self):
        src = """
        try {
            TestRun::failOrSkipConnect("no db", ex0);
        } catch (hash<ExceptionInfo> ex) {
            testSkip("wrong reason: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_test_skip_in_try_with_empty_catch(self):
        src = """
        try {
            testSkip("real reason");
        } catch () {
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_test_skip_in_try_with_negated_error_reskip(self):
        src = """
        try {
            probe.connect("[::1]:" + port, 500ms);
            testSkip("host does not silently drop");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SOCKET-TIMEOUT") {
                testSkip("wrong: " + ex.err);
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_test_skip_in_try_with_filtered_reskip_before_rethrow(self):
        src = """
        try {
            testSkip("external service unavailable: HTTP 503");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.desc =~ /503/) {
                testSkip("re-skipped");
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_test_skip_in_try_with_rethrow_only_in_nested_catch(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            try {
                cleanup();
            } catch (hash<ExceptionInfo> ex2) {
                rethrow;
            }
            testSkip("wrong reason: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_test_skip_in_try_with_braceless_try_catch(self):
        src = """
        try testSkip("real reason");
        catch (hash<ExceptionInfo> ex) testSkip("wrong reason");
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_braceless_try_with_hash_indexing_expression(self):
        src = """
        try h{"a"} = testSkip("real reason");
        catch (hash<ExceptionInfo> ex) {
            testSkip("wrong reason: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_allows_test_skip_in_try_when_catch_rethrows_skip(self):
        src = """
        try {
            if (!ok) {
                testSkip("real reason");
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "TEST-SKIPPED-EXCEPTION" /* preserve skip */) {
                rethrow;
            }
            testSkip("connect failed: " + ex.err);
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_test_skip_in_try_when_else_if_rethrows_skip(self):
        src = """
        try {
            if (!ok) {
                testSkip("real reason");
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SOME-OTHER-ERROR") {
                handle_other();
            } else if (ex.err == "TEST-SKIPPED-EXCEPTION") {
                rethrow;
            }
            testSkip("connect failed: " + ex.err);
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_test_skip_in_try_when_catch_rethrows_all_except_one_error(self):
        src = """
        try {
            string u = convert_encoding(raw, "UTF-8");
            if (u != text) {
                testSkip("wrong decode");
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "ENCODING-CONVERSION-ERROR") {
                rethrow;
            }
            testSkip("unsupported encoding");
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_test_skip_in_try_with_cleanup_and_rethrow(self):
        src = """
        try {
            if (!ok) {
                testSkip("real reason");
            }
        } catch (hash<ExceptionInfo> ex) {
            cleanup();
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_test_skip_outside_try(self):
        src = """
        bool ok = False;
        try {
            ok = check();
        } catch (hash<ExceptionInfo> ex) {
            testSkip("check failed: " + ex.err);
        }
        if (!ok) {
            testSkip("real reason");
        }
        """
        self.assertEqual([], self.check(src))

    # --- Unit tests: Rule 2 (catch-all around assertions ending in testSkip) ---

    def test_flags_catch_all_around_assertions_ending_in_skip(self):
        src = """
        try {
            assertTrue(wsc.isHttp2(), "should use HTTP/2");
        } catch (hash<ExceptionInfo> ex) {
            testSkip("probe failed: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_qualified_assert_around_catch_all_skip(self):
        src = """
        try {
            self.assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            testSkip("probe failed: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_both_rules_when_try_has_assert_and_test_skip(self):
        src = """
        try {
            assertTrue(wsc.isHttp2());
            if (!got_echo) {
                testSkip("no echo");
            }
        } catch (hash<ExceptionInfo> ex) {
            testSkip("probe failed: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual({"testSkip-in-try", "assert-to-skip"}, {x[1] for x in v})

    def test_flags_partial_rethrow_then_unconditional_skip_around_assertions(self):
        src = """
        try {
            assertEq("a", val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "FATAL-ERROR") {
                rethrow;
            }
            testSkip("skipped: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_else_branch_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "FATAL-ERROR") {
                rethrow;
            } else {
                testSkip("skipped: " + ex.err);
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_negated_error_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "EXPECTED-ERR") {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_negated_regex_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "FATAL") {
                rethrow;
            }
            if (ex.err !~ /^FATAL/) {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_unfiltered_flag_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (live_mode) {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_negated_error_anded_with_flag_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "FOO" && allow_skip) {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_nested_if_else_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (flag) {
                if (ex.err == "FOO") {
                    rethrow;
                } else {
                    testSkip("bad: " + ex.err);
                }
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_vacuous_assert_before_unconditional_skip(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            assertTrue(exists ex);
            testSkip("skipped: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_vacuous_assert_true_before_unconditional_skip(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            assertTrue(True, "got " + ex.err);
            testSkip("skipped: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_fail_call_inside_try_with_catch_all_skip(self):
        src = """
        try {
            if (!ok) {
                fail("must succeed");
            }
        } catch (hash<ExceptionInfo> ex) {
            testSkip("not supported: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_allows_specific_error_skip_with_rethrow_around_assertions(self):
        src = """
        try {
            auto r = client.get("/test");
            assertEq(200, r.status_code);
        } catch (hash<ExceptionInfo> ex) {
            if (QUnit::Test::isConnectionError(ex) || ex.err == "SOCKET-TIMEOUT") {
                testSkip("network unavailable: " + ex.desc);
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_specific_error_skip_with_else_rethrow(self):
        src = """
        try {
            assertTrue(ok);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "UNSUPPORTED") {
                testSkip("unsupported API");
            } else {
                rethrow;
            }
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_assert_guarded_catch_with_conditional_skip(self):
        src = """
        try {
            rc.get("/missing");
            assertTrue(False, "expected error");
        } catch (hash<ExceptionInfo> ex) {
            assertEq("REST-RESPONSE-ERROR", ex.err);
            if (ex.arg.http_version != "2.0") {
                testSkip("not HTTP/2");
            }
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_exact_skip_then_assert_in_catch(self):
        src = """
        try {
            call_function("dbg_hook");
            fail("expected error");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "NO-FUNCTION" || ex.err == "UNDEFINED-FUNCTION-CALL") {
                testSkip("debug build required");
            }
            assertEq("DBG-ARGUMENT-ERROR", ex.err);
        }
        """
        self.assertEqual([], self.check(src))

    def test_ignores_comments_strings_and_regexes(self):
        src = r"""
        # try { assertTrue(x); testSkip("x"); } catch (hash<ExceptionInfo> ex) { testSkip("y"); }
        string s = "try { assertTrue(x); testSkip('x'); } catch (ex) { testSkip('y'); }";
        if (s =~ /try \{ testSkip\(.*\) \} catch \(ex\) \{ testSkip\(.*\) \}/) {
            assertTrue(True);
        }
        """
        self.assertEqual([], self.check(src))

    # --- Unit tests: local skip helpers (B1) ---

    def test_flags_local_skip_helper_inside_try(self):
        src = """
        class T {
            constructor() {
                try {
                    ds = getDatasource();
                } catch (hash<ExceptionInfo> ex) {
                    printf("%s: %s\\n", ex.err, ex.desc);
                }
            }
            private Datasource getDatasource() {
                if (!connstr) {
                    testSkip("no DB connection");
                }
                return new Datasource(connstr);
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])
        self.assertIn("getDatasource()", v[0][2])

    def test_flags_transitive_local_skip_helper_inside_try(self):
        src = """
        class T {
            run() {
                try {
                    self.outerHelper();
                } catch (hash<ExceptionInfo> ex) {
                    testSkip("wrong: " + ex.err);
                }
            }
            private outerHelper() {
                innerHelper();
            }
            private innerHelper() {
                testSkip("real reason");
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])
        self.assertIn("outerHelper()", v[0][2])

    def test_allows_local_skip_helper_in_try_when_catch_rethrows_skip(self):
        src = """
        class T {
            run() {
                try {
                    callApi();
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "TEST-SKIPPED-EXCEPTION") {
                        rethrow;
                    }
                    err = ex;
                }
            }
            private callApi() {
                testSkip("billing required");
            }
        }
        """
        self.assertEqual([], self.check(src))

    def test_ignores_call_reference_and_shadowed_parameter_for_local_helper(self):
        src = """
        class T {
            constructor() {
                try {
                    addTestCase("case", \\helperTest());
                } catch (hash<ExceptionInfo> ex) {
                    printf("%s\\n", ex.err);
                }
            }
            helperTest() {
                testSkip("not configured");
            }
            private runWithCallback(code helperTest) {
                try {
                    helperTest();
                } catch (hash<ExceptionInfo> ex) {
                    assertEq("EXPECTED", ex.err);
                }
            }
        }
        """
        self.assertEqual([], self.check(src))

    # --- Unit tests: S1 (=== / !==, !(...) negation, desc-only filters) ---

    def test_flags_strict_inequality_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err !== "SOCKET-TIMEOUT") {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_allows_strict_equality_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err === "SOCKET-TIMEOUT" && allow_skip) {
                testSkip("timed out");
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    def test_flags_negated_parenthesized_equality_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (!(ex.err == "SOCKET-TIMEOUT")) {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_negated_disjunction_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (!(ex.err == "SOCKET-TIMEOUT" || ex.err === "SOCKET-CONNECT-ERROR")) {
                testSkip("skipped: " + ex.err);
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_desc_only_filter_skip_around_assertions(self):
        src = """
        try {
            assertEq(1, val, "timeout check");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.desc =~ /timeout/i) {
                testSkip("timed out");
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_desc_only_or_disjunct_skip_around_assertions(self):
        src = """
        try {
            assertTrue(exists obj);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "UNKNOWN-CLASS" || ex.desc =~ /MissingClass/) {
                testSkip("missing class");
            }
            rethrow;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_allows_exact_err_anded_with_desc_filter_around_assertions(self):
        src = """
        try {
            assertTrue(ok);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "HTTP-CLIENT-CONSTRUCTOR-ERROR" && ex.desc =~ /HTTP\\/3/) {
                testSkip("HTTP/3 unavailable");
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    # --- Unit tests: S2 (eliminated false positives on valid guards / rethrows / deferred closures) ---

    def test_allows_test_skip_in_try_with_neq_guard_then_rethrow(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "TEST-SKIPPED-EXCEPTION") {
                testSkip("env: " + ex.err);
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    def test_allows_test_skip_in_try_with_strict_neq_and_negated_regex_then_rethrow(self):
        src1 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err !== "TEST-SKIPPED-EXCEPTION") {
                testSkip("env: " + ex.err);
            }
            rethrow;
        }
        """
        src2 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err !~ /^TEST-/) {
                testSkip("env: " + ex.err);
            }
            rethrow;
        }
        """
        src3 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (!(ex.err == "TEST-SKIPPED-EXCEPTION")) {
                testSkip("env: " + ex.err);
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src1))
        self.assertEqual([], self.check(src2))
        self.assertEqual([], self.check(src3))

    def test_flags_test_skip_in_try_with_neq_guard_missing_rethrow(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "TEST-SKIPPED-EXCEPTION") {
                testSkip("env: " + ex.err);
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_allows_explicit_throw_ex_err_as_rethrow(self):
        src1 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            cleanup();
            throw ex.err, ex.desc, ex.arg;
        }
        """
        src2 = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SOCKET-CONNECT-ERROR") {
                testSkip("no server");
            }
            throw ex.err, ex.desc, ex.arg;
        }
        """
        self.assertEqual([], self.check(src1))
        self.assertEqual([], self.check(src2))

    def test_flags_throw_other_err_not_treated_as_rethrow(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            throw "WRAPPED-ERROR", ex.desc;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_allows_deferred_closure_with_test_skip_or_assert_inside_try(self):
        src1 = """
        try {
            code cb = sub () {
                testSkip("deferred skip");
            };
            addTestCase("deferred", cb);
        } catch (hash<ExceptionInfo> ex) {
            printf("setup failed: %s\\n", ex.err);
        }
        """
        src2 = """
        try {
            code cb = sub () {
                assertTrue(False);
            };
            register(cb);
        } catch (hash<ExceptionInfo> ex) {
            testSkip("setup failed: " + ex.err);
        }
        """
        self.assertEqual([], self.check(src1))
        self.assertEqual([], self.check(src2))

    def test_flags_immediately_invoked_closure_and_assert_throws_inside_try(self):
        src1 = """
        try {
            sub () {
                testSkip("immediate skip");
            }();
        } catch (hash<ExceptionInfo> ex) {
            testSkip("wrong: " + ex.err);
        }
        """
        src2 = """
        try {
            assertThrows("FOO", sub () {
                do_thing();
            });
        } catch (hash<ExceptionInfo> ex) {
            testSkip("wrong: " + ex.err);
        }
        """
        v1 = self.check(src1)
        self.assertEqual(1, len(v1))
        self.assertEqual("testSkip-in-try", v1[0][1])
        v2 = self.check(src2)
        self.assertEqual(1, len(v2))
        self.assertEqual("assert-to-skip", v2[0][1])

    # --- Unit tests: S3 (killing surviving checker mutants CM1 and CM3) ---

    def test_flags_assert_to_skip_with_rethrow_only_in_nested_catch(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            try {
                cleanup();
            } catch (hash<ExceptionInfo> ex2) {
                rethrow;
            }
            if (ex.err == "SOCKET-CONNECT-ERROR") {
                testSkip("no server");
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    def test_flags_exact_error_skip_without_rethrow_around_assertions(self):
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SOCKET-CONNECT-ERROR") {
                testSkip("no server");
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])

    # --- Unit tests: operator precedence, else-rethrow, conjunctions, throw expression, loop break ---

    def test_flags_or_with_leading_and_precedence_in_exact_other_err(self):
        src1 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OTHER" && flag || ex.desc =~ /reason/) {
                testSkip("wrong");
            }
            rethrow;
        }
        """
        src2 = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (!(ex.err == "FOO" && flag || ex.err == "TEST-EXCEPTION")) {
                rethrow;
            }
            testSkip("skipped");
        }
        """
        v1 = self.check(src1)
        self.assertEqual(1, len(v1))
        self.assertEqual("testSkip-in-try", v1[0][1])
        v2 = self.check(src2)
        self.assertEqual(1, len(v2))
        self.assertEqual("assert-to-skip", v2[0][1])

    def test_allows_else_rethrow_after_disjoint_if_in_rule_1(self):
        src1 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SOCKET-CONNECT-ERROR") {
                testSkip("connect error");
            } else {
                rethrow;
            }
        }
        """
        src2 = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "TEST-SKIPPED-EXCEPTION") {
                testSkip("env: " + ex.err);
            } else {
                rethrow;
            }
        }
        """
        self.assertEqual([], self.check(src1))
        self.assertEqual([], self.check(src2))

    def test_conjunction_handles_nested_or_desc_and_predicate_filters(self):
        bad = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if ((ex.err == "A" || ex.desc =~ /foo/) && allow_skip) {
                testSkip("skipped");
            }
            rethrow;
        }
        """
        good1 = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "FOO" && QUnit::Test::isConnectionError(ex)) {
                testSkip("conn");
            }
            rethrow;
        }
        """
        good2 = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "FOO" && ex.arg.status_code == 403) {
                testSkip("forbidden");
            }
            rethrow;
        }
        """
        v = self.check(bad)
        self.assertEqual(1, len(v))
        self.assertEqual("assert-to-skip", v[0][1])
        self.assertEqual([], self.check(good1))
        self.assertEqual([], self.check(good2))

    def test_flags_mutated_throw_ex_err_expression(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            throw ex.err + "-WRAPPED", ex.desc;
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_allows_loop_local_break_before_rethrow_in_catch(self):
        src = """
        try {
            testSkip("real reason");
        } catch (hash<ExceptionInfo> ex) {
            foreach string x in (xs) {
                if (x == "a") {
                    break;
                }
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    # --- Unit tests: fu2 S1 (killing RM2, RM3, RM5, RM7) & S2 (cross-file skip helpers, direct throw, err+desc) ---

    def test_flags_test_skip_in_try_when_rethrow_guard_excludes_skip(self):
        # Kills RM7: _cond_guarantees_err() allow-list `!=` must check literal != target_err
        src = """
        try {
            testSkip("real");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "TEST-SKIPPED-EXCEPTION") {
                rethrow;
            }
            testSkip("wrong: " + ex.err);
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])

    def test_allows_helper_call_taking_err_and_desc_around_assertions(self):
        # Kills RM3: _is_desc_only_filter() must not reject conditions that also pass ex.err
        src = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            if (checkErr(ex.err, ex.desc)) {
                testSkip("t");
            }
            rethrow;
        }
        """
        self.assertEqual([], self.check(src))

    def test_flags_local_skip_helper_with_returns_clause_inside_try(self):
        # Kills RM5: _find_local_defs() must handle `returns Type` between params and `{`
        src = """
        class T {
            constructor() {
                try {
                    ds = getDs();
                } catch (hash<ExceptionInfo> ex) {
                    printf("%s\\n", ex.err);
                }
            }
            private getDs() returns Datasource {
                testSkip("no DB");
            }
        }
        """
        v = self.check(src)
        self.assertEqual(1, len(v))
        self.assertEqual("testSkip-in-try", v[0][1])
        self.assertIn("getDs()", v[0][2])

    def test_allows_local_helper_registering_deferred_skip_closure_inside_try(self):
        # Kills RM2: _find_local_skip_helpers() must strip uninvoked closures from helper bodies
        src = """
        class T {
            constructor() {
                try {
                    registerCases();
                } catch (hash<ExceptionInfo> ex) {
                    printf("%s\\n", ex.err);
                }
            }
            private registerCases() {
                addTestCase("x", sub () { testSkip("later"); });
            }
        }
        """
        self.assertEqual([], self.check(src))

    def test_flags_cross_file_skip_helpers_inside_try(self):
        for src in (
            """
            try {
                LiveProvider::require("openai");
            } catch (hash<ExceptionInfo> ex) {
                testSkip("wrong: " + ex.err);
            }
            """,
            """
            try {
                LiveProvider :: require("openai", "KEY");
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
            """
            try {
                LiveProviderTest::LiveProvider::require("openai", "KEY");
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
            """
            try {
                ::LiveProvider::require("openai", "KEY");
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
            """
            try {
                require_qcc_compiler();
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
        ):
            v = self.check(src)
            self.assertEqual(1, len(v), src)
            self.assertEqual("testSkip-in-try", v[0][1])

        # Call reference is not an invocation
        src_ref = """
        try {
            code c = \\LiveProvider::require();
        } catch (hash<ExceptionInfo> ex) {
            printf("%s\\n", ex.err);
        }
        """
        self.assertEqual([], self.check(src_ref))

    def test_allows_unit_test_asserting_test_skipped_exception_in_catch(self):
        for src in (
            """
            try {
                LiveProvider::require("mistral", ("A", "B"));
                assertTrue(False, "require() skips");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                assertEq(reason, ex.desc);
            }
            """,
            """
            try {
                testSkip("expected");
            } catch (hash<ExceptionInfo> ex) {
                assertEq(ex.err, 'TEST-SKIPPED-EXCEPTION');
            }
            """,
        ):
            self.assertEqual([], self.check(src), src)

        # Negative cases: asserting a different error or vacuous assertTrue(True, ...) must still be flagged
        for bad in (
            """
            try {
                LiveProvider::require("mistral", ("A",));
            } catch (hash<ExceptionInfo> ex) {
                assertEq("OTHER-ERROR", ex.err);
            }
            """,
            """
            try {
                testSkip("real");
            } catch (hash<ExceptionInfo> ex) {
                assertTrue(True, ex.err);
            }
            """,
        ):
            v = self.check(bad)
            self.assertEqual(1, len(v), bad)
            self.assertEqual("testSkip-in-try", v[0][1])

    def test_flags_direct_throw_test_skipped_exception_in_try_and_catch(self):
        for src in (
            """
            try {
                throw "TEST-SKIPPED-EXCEPTION", "real reason";
            } catch (hash<ExceptionInfo> ex) {
                testSkip("wrong: " + ex.err);
            }
            """,
            """
            try {
                throw /* skip */ 'TEST-SKIPPED-EXCEPTION', "real reason";
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
            """
            try {
                throw
                    "TEST-SKIPPED-EXCEPTION", "multi-line";
            } catch (hash<ExceptionInfo> ex) {
                printf("%s\\n", ex.err);
            }
            """,
            """
            try {
                testSkip("real");
            } catch (hash<ExceptionInfo> ex) {
                if (ex.desc =~ /503/) {
                    throw "TEST-SKIPPED-EXCEPTION", "rewritten";
                }
                rethrow;
            }
            """,
        ):
            v = self.check(src)
            self.assertEqual(1, len(v), src)
            self.assertEqual("testSkip-in-try", v[0][1])

        src_rule2_catch_throw = """
        try {
            assertEq(1, val);
        } catch (hash<ExceptionInfo> ex) {
            throw "TEST-SKIPPED-EXCEPTION", "bad: " + ex.err;
        }
        """
        vr2 = self.check(src_rule2_catch_throw)
        self.assertEqual(1, len(vr2))
        self.assertEqual("assert-to-skip", vr2[0][1])

        src_helper = """
        class T {
            run() {
                try {
                    skipNow();
                } catch (hash<ExceptionInfo> ex) {
                    printf("%s\\n", ex.err);
                }
            }
            private skipNow() {
                throw "TEST-SKIPPED-EXCEPTION", "real reason";
            }
        }
        """
        src_string = """
        try {
            string s = 'throw "TEST-SKIPPED-EXCEPTION", "not code"';
        } catch (hash<ExceptionInfo> ex) {
            printf("%s\\n", ex.err);
        }
        """
        vh = self.check(src_helper)
        self.assertEqual(1, len(vh))
        self.assertEqual("testSkip-in-try", vh[0][1])
        self.assertIn("skipNow()", vh[0][2])
        self.assertEqual([], self.check(src_string))

    def test_flags_concatenated_err_desc_and_get_exception_string_around_assertions(self):
        for bad in (
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((ex.err + ": " + ex.desc) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (get_exception_string(ex) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
        ):
            v = self.check(bad)
            self.assertEqual(1, len(v), bad)
            self.assertEqual("assert-to-skip", v[0][1])

        for good in (
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "SOCKET-TIMEOUT" && get_exception_string(ex) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (checkErr(ex.err + suffix, ex.desc)) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "FOO" ? (ex.err + ": " + ex.desc) =~ /bar/ : False) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
        ):
            self.assertEqual([], self.check(good), good)

    # --- Unit tests: fu3 (B1 assertEq-then-skip hole, S1 wrapped err+desc, S2 documented variable throw) ---

    def test_flags_assert_skip_exception_followed_by_skip_or_exit(self):
        # B1: asserting TEST-SKIPPED-EXCEPTION must not stop scanning later statements in catch
        for bad in (
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                testSkip("wrong reason");
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                throw "TEST-SKIPPED-EXCEPTION", "wrong reason";
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                if (ex.desc =~ /real/) {
                    testSkip("wrong reason");
                }
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                return;
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err, testSkip("wrong reason"));
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                while (False) {
                    assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                }
            }
            """,
            """
            try {
                testSkip("real reason");
            } catch (hash<ExceptionInfo> ex) {
                cond && assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
            }
            """,
        ):
            v = self.check(bad)
            self.assertEqual(1, len(v), bad)
            self.assertEqual("testSkip-in-try", v[0][1])

        # Positive control: clean unit test asserting TEST-SKIPPED-EXCEPTION and inspecting ex.desc stays allowed
        for good in (
            """
            try {
                LiveProvider::require("mistral", ("A",));
                fail("expected skip");
            } catch (hash<ExceptionInfo> ex) {
                /* comment */ self.assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
                assertRegex("mistral", ex.desc);
            }
            """,
            """
            try {
                testSkip("expected");
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OTHER-ERR") {
                    testSkip("other");
                }
                assertEq("TEST-SKIPPED-EXCEPTION", ex.err);
            }
            """,
        ):
            self.assertEqual([], self.check(good), good)

        # Direct helper check with leading comment inside span (verifies m.start(1) mask offset)
        raw_stmt = '/* lead */ assertEq("TEST-SKIPPED-EXCEPTION", ex.err);'
        self.assertTrue(_stmt_asserts_skip_exception(raw_stmt, qar.code_mask(raw_stmt), (0, len(raw_stmt)), "ex"))

    def test_flags_wrapped_err_desc_concatenation_around_assertions(self):
        # S1: function or zero-arg method wrappers around either side of err+desc concatenation must be flagged
        for bad in (
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((ex.err + ": " + trim(ex.desc)) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((ex.err + ": " + ::trim(ex.desc)) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((Qore::tolower(ex.err) + ": " + Qore::trim(ex.desc)) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((tolower(ex.err) + ": " + ex.desc) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((trim(ex.err).lwr() + ": " + ex.desc) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((tolower(trim(ex.err)).lwr() + ": " + trim(ex.desc).lwr()) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((trim(ex.desc) + ": " + tolower(ex.err)) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if ((ex.err.trim().lwr() + ": " + ex.desc.trim().lwr()) =~ /timeout/i) {
                    testSkip("timed out");
                }
                rethrow;
            }
            """,
        ):
            v = self.check(bad)
            self.assertEqual(1, len(v), bad)
            self.assertEqual("assert-to-skip", v[0][1])

        # Negative controls: separate arguments, method on unrelated object, unbalanced outer call, ternary or && guard
        for good in (
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (checkErr(ex.err + suffix, trim(ex.desc))) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (obj.checkErr(ex.err) + trim(ex.desc)) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (checkErr(x, ex.err) + trim(ex.desc)) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "FOO" ? (ex.err + ": " + trim(ex.desc)) =~ /bar/ : False) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
            """
            try {
                assertEq(1, val);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "SOCKET-TIMEOUT" && (ex.err + ": " + trim(ex.desc)) =~ /timeout/i) {
                    testSkip("ok");
                }
                rethrow;
            }
            """,
        ):
            self.assertEqual([], self.check(good), good)

    def test_indirect_variable_throw_is_documented_limitation(self):
        # S2: indirect `throw e, ...` through a variable requires dataflow analysis and is documented as a limit
        src = """
        try {
            string e = "TEST-SKIPPED-EXCEPTION";
            throw e, "real reason";
        } catch (hash<ExceptionInfo> ex) {
            printf("%s\\n", ex.err);
        }
        """
        self.assertEqual([], self.check(src))

    # --- Live repository scan ---

    def test_no_bad_skip_in_catch_in_repository(self):
        findings = []
        for path in test_sources():
            text = path.read_text(encoding="utf-8", errors="replace")
            for line, kind, msg in find_violations(text, self.assert_re):
                findings.append(f"{path.relative_to(ROOT)}:{line}: [{kind}] {msg}")
        self.assertEqual(
            [],
            findings,
            "Found testSkip-in-try or assert-to-skip catch violations (qore#9103):\n"
            + "\n".join(findings),
        )


if __name__ == "__main__":
    unittest.main()
