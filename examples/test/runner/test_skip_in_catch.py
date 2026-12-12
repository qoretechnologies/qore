#!/usr/bin/env python3
"""Test skips must not be swallowed or rewritten by an enclosing catch, and catch-alls must not turn assertion
failures into skips (qore#9103).

QUnit reports a skipped test case by throwing ``TEST-SKIPPED-EXCEPTION`` and a failed assertion by throwing
``TEST-EXCEPTION`` (or ``TEST-FAILED-EXCEPTION``).  Two try/catch patterns silently corrupt test outcomes:

1. ``testSkip()`` (or a skip helper such as ``TestRun::failOrSkipConnect()`` / ``TestRun::skipOrFail()``)
   inside a ``try`` block whose ``catch`` does not rethrow ``TEST-SKIPPED-EXCEPTION``:
   the ``catch`` intercepts the skip and either silently swallows it or calls ``testSkip()`` again with a
   misleading reason (for example ``TEST-SKIPPED-EXCEPTION``).  Move ``testSkip()`` outside the ``try`` block,
   or rethrow ``TEST-SKIPPED-EXCEPTION`` before handling any other exception in ``catch``.

2. A ``try`` block containing QUnit assertions (``assert*()``, ``fail()``, ``testAssertion*()``) paired with
   a ``catch`` block that can reach ``testSkip()`` on an assertion failure (a catch-all with no ``rethrow``
   and no assertion on ``ex.err``, an unguarded top-level or ``else`` ``testSkip()``, a condition that does
   not filter ``ex`` at all, or a negated ``ex.err != ...`` / ``ex.err !~ ...`` check before ``testSkip()``).
   Narrow the ``try`` block to the operation that checks the environment condition, or skip only on exact,
   named error conditions and ``rethrow`` everything else.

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
SKIP_HELPER_NAMES = ("testSkip", "failOrSkipConnect", "skipOrFail")

#: optional receiver qualifier (self., t., TestRun::, ...) matching test_qunit_assert_results.py
QUALIFIER = r"(?<![\w.:])(?:(?:self|[A-Za-z_]\w*)\s*(?:\.|::)\s*)?"

SKIP_CALL_RE = re.compile(
    QUALIFIER + r"\b(?:" + "|".join(SKIP_HELPER_NAMES) + r")\s*\("
)
RETHROW_RE = re.compile(r"(?<![\w.])\brethrow\b")
EARLY_EXIT_RE = re.compile(r"(?<![\w.])\b(?:return|continue|break)\b")
TRY_RE = re.compile(r"(?<![\w.:])\btry\b")

#: QUnit assertion/fail methods read dynamically from QUnit.qm plus fail/testAssertion*
EXTRA_ASSERT_NAMES = ("fail", "testAssertion", "testAssertionValue", "testNullAssertion")

#: compound statement keywords whose trailing '{ ... }' terminates the statement (unlike hash literals / indexing)
COMPOUND_HEAD_WORDS = frozenset((
    "if", "else", "for", "foreach", "while", "switch", "try", "catch",
    "on_exit", "on_success", "on_error", "synchronized", "sub",
))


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

    raw = _strip_comments_only(expr, emask, 0, len(expr)).strip()
    # Direct equality: ex.err == "TEST-SKIPPED-EXCEPTION" (or reversed)
    if re.fullmatch(rf"{v}\.err\s*==\s*['\"]{t}['\"]", raw) or re.fullmatch(
        rf"['\"]{t}['\"]\s*==\s*{v}\.err", raw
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
    # Allow-list inequality: ex.err != "OTHER-ERR" where "OTHER-ERR" != target_err
    m_neq = re.fullmatch(rf"{v}\.err\s*!=\s*(['\"])([^'\"]+)\1", raw) or re.fullmatch(
        rf"(['\"])([^'\"]+)\1\s*!=\s*{v}\.err", raw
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

    and_parts = _split_top_level_op(expr, emask, "&&")
    if len(and_parts) > 1:
        return any(_cond_is_exact_other_err(expr, emask, part, catch_var, target_err) for part in and_parts)

    or_parts = _split_top_level_op(expr, emask, "||")
    if len(or_parts) > 1:
        return all(_cond_is_exact_other_err(expr, emask, part, catch_var, target_err) for part in or_parts)

    raw = _strip_comments_only(expr, emask, 0, len(expr)).strip()
    m_eq = re.fullmatch(rf"{v}\.err\s*==\s*(['\"])([^'\"]+)\1", raw) or re.fullmatch(
        rf"(['\"])([^'\"]+)\1\s*==\s*{v}\.err", raw
    )
    if m_eq and m_eq.group(2) != target_err:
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
    return False


def _cond_allows_test_exception_skip(sub, local_mask, cond_span, catch_var):
    """True when a skip-guard condition can accept TEST-EXCEPTION (unfiltered, negated !=, or negated !~)."""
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

    # For top-level AND conjuncts: if any conjunct explicitly excludes TEST-EXCEPTION (e.g.
    # ex.err == "SPECIFIC" or ex.err =~ /^HTTP/), the whole AND excludes TEST-EXCEPTION;
    # otherwise if a conjunct is a negated ex.err check that matches TEST-EXCEPTION (e.g.
    # ex.err != "FOO" && allow_skip), the whole AND can still turn TEST-EXCEPTION into a skip.
    and_parts = _split_top_level_op(expr, emask, "&&")
    if len(and_parts) > 1:
        if any(_cond_is_exact_other_err(expr, emask, part, catch_var, "TEST-EXCEPTION") for part in and_parts):
            return False
        if any(_cond_guarantees_err(expr, emask, part, catch_var, "TEST-EXCEPTION") for part in and_parts):
            return True
        return False

    return _cond_guarantees_err(expr, emask, (0, len(expr)), catch_var, "TEST-EXCEPTION")


def _body_unconditionally_rethrows(sub, local_mask, body_span):
    """True if body_span has a top-level `rethrow;` before any skip call or early exit."""
    b_start, b_end = body_span
    body_sub = sub[b_start:b_end]
    body_mask = local_mask[b_start:b_end]
    for kind, data in _parse_top_level_statements(body_sub, body_mask):
        if kind == "stmt":
            code = _masked_slice(body_sub, body_mask, data[0], data[1])
            if SKIP_CALL_RE.search(code) or EARLY_EXIT_RE.search(code):
                return False
            if re.match(r"^\s*rethrow\s*;", code):
                return True
        else:
            for _, br_span in data:
                code = _masked_slice(body_sub, body_mask, br_span[0], br_span[1])
                if SKIP_CALL_RE.search(code) or EARLY_EXIT_RE.search(code):
                    return False
    return False


def _stmt_is_unconditional_rethrow(sub, local_mask, span):
    code = _masked_slice(sub, local_mask, span[0], span[1])
    return bool(re.match(r"^\s*rethrow\s*;", code))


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


def check_skip_in_try(text, mask, tc):
    """Rule 1: flags testSkip()/skip-helper inside a try block whose catch does not rethrow TEST-SKIPPED-EXCEPTION."""
    tb_start, tb_end = tc["try_span"]
    try_code = _masked_slice(text, mask, tb_start, tb_end)
    if not SKIP_CALL_RE.search(try_code):
        return None

    cb_start, cb_end = tc["catch_span"]
    catch_sub = text[cb_start:cb_end]
    local_mask = _strip_nested_try_catches(text, mask, cb_start, cb_end)
    catch_var = tc["catch_var"]

    for kind, data in _parse_top_level_statements(catch_sub, local_mask):
        if kind == "stmt":
            if _stmt_is_unconditional_rethrow(catch_sub, local_mask, data):
                return None
            code = _masked_slice(catch_sub, local_mask, data[0], data[1])
            if SKIP_CALL_RE.search(code) or EARLY_EXIT_RE.search(code):
                return (
                    tc["line"],
                    "testSkip-in-try",
                    "testSkip() inside try block is intercepted by catch before rethrowing TEST-SKIPPED-EXCEPTION",
                )
        else:
            # Walk if / else-if / else branches in order: if an earlier branch provably does not match
            # TEST-SKIPPED-EXCEPTION, a later `else if (ex.err == "TEST-SKIPPED-EXCEPTION") { rethrow; }`
            # still guarantees rethrowing TEST-SKIPPED-EXCEPTION.
            can_reach_later = True
            for cond_span, br_span in data:
                if can_reach_later and cond_span is not None and _cond_guarantees_err(
                    catch_sub, local_mask, cond_span, catch_var, "TEST-SKIPPED-EXCEPTION"
                ) and _body_unconditionally_rethrows(catch_sub, local_mask, br_span):
                    return None
                br_code = _masked_slice(catch_sub, local_mask, br_span[0], br_span[1])
                if not _cond_is_exact_other_err(
                    catch_sub, local_mask, cond_span, catch_var, "TEST-SKIPPED-EXCEPTION"
                ):
                    can_reach_later = False
                    if SKIP_CALL_RE.search(br_code) or EARLY_EXIT_RE.search(br_code):
                        return (
                            tc["line"],
                            "testSkip-in-try",
                            "testSkip() inside try block is intercepted by catch before rethrowing "
                            "TEST-SKIPPED-EXCEPTION",
                        )

    return (
        tc["line"],
        "testSkip-in-try",
        "testSkip() inside try block is swallowed by catch without rethrowing TEST-SKIPPED-EXCEPTION",
    )


def _check_assert_catch_stmts(sub, local_mask, catch_var, assert_re, line):
    """Recursively checks statements in a catch block for paths turning TEST-EXCEPTION into a skip."""
    for kind, data in _parse_top_level_statements(sub, local_mask):
        if kind == "stmt":
            if _stmt_is_unconditional_rethrow(sub, local_mask, data):
                return None
            if _stmt_asserts_catch_err(sub, local_mask, data, catch_var, assert_re):
                return None
            code = _masked_slice(sub, local_mask, data[0], data[1])
            if SKIP_CALL_RE.search(code):
                return (
                    line,
                    "assert-to-skip",
                    "catch block reaches unconditional testSkip() around assertions without rethrowing "
                    "TEST-EXCEPTION",
                )
        else:
            can_reach_later = True
            for cond_span, br_span in data:
                if can_reach_later and cond_span is not None and _cond_guarantees_err(
                    sub, local_mask, cond_span, catch_var, "TEST-EXCEPTION"
                ) and _body_unconditionally_rethrows(sub, local_mask, br_span):
                    return None

                br_sub = sub[br_span[0]:br_span[1]]
                br_mask = local_mask[br_span[0]:br_span[1]]
                br_code = _masked_slice(br_sub, br_mask, 0, len(br_sub))
                if SKIP_CALL_RE.search(br_code):
                    if cond_span is None:
                        return (
                            line,
                            "assert-to-skip",
                            "else branch in catch around assertions turns assertion failures into a skip",
                        )
                    if _cond_allows_test_exception_skip(sub, local_mask, cond_span, catch_var):
                        # If the branch itself has an inner if/rethrow filtering TEST-EXCEPTION before
                        # reaching testSkip(), recurse; otherwise flag directly.
                        if RETHROW_RE.search(br_code):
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
    try_code = _masked_slice(text, mask, tb_start, tb_end)
    if not assert_re.search(try_code):
        return None

    cb_start, cb_end = tc["catch_span"]
    catch_sub = text[cb_start:cb_end]
    local_mask = _strip_nested_try_catches(text, mask, cb_start, cb_end)
    outer_catch_code = _masked_slice(catch_sub, local_mask, 0, len(catch_sub))
    if not SKIP_CALL_RE.search(outer_catch_code):
        return None

    catch_var = tc["catch_var"]

    # If catch has neither rethrow nor a meaningful assertion on ex.err, it is a catch-all skip.
    if not RETHROW_RE.search(outer_catch_code) and not _catch_has_meaningful_assert(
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
    if not any(name in text for name in SKIP_HELPER_NAMES):
        return []
    mask = qar.code_mask(text)
    violations = []
    for tc in find_try_catches(text, mask):
        v1 = check_skip_in_try(text, mask, tc)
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
