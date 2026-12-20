#!/usr/bin/env python3
# -*- mode: python; indent-tabs-mode: nil -*-
#
# qfmt-token-diff.py Copyright 2026 Qore Technologies, s.r.o.
#
# Compares the code tokens of Qore sources before and after formatting with qfmt; used by qfmt-load-sweep.sh.
#
# The tokens are those of the code without whitespace and comments; strings and regular expressions are single
# tokens, operators are kept whole ("...", "..", "!~", "=~", "?:", "?*", ...), and "<" also records whether it
# follows a word without whitespace (so that "hash<T>{" and "hash < T > {" differ).
#
# Allowed normalisations: "?:" -> "?*", "case =~ /re/" -> "case /re/", the order of regex option letters.
#
# The token sequences are diffed (first by statement, then by token) and each change is classified:
#   VARARGS                 a "..." was removed
#   CASE-NOT-MATCH          a "!~" after "case" was removed
#   PAREN-RANGE             only parentheses changed, and an added or removed pair encloses a range operator ".."
#                           (changes the grouping, ex: "a..b - c" -> "(a .. b) - c")
#   EMPTY-INIT-DROPPED      "()" removed before ";" (ex: "list<auto> x();" -> "list<auto> x;": a hashdecl member
#                           then has no default value)
#   PAREN-ADDED             a pair of parentheses was added otherwise (not proven harmless: check the context)
#   PAREN-REMOVED           a pair of parentheses was removed otherwise (ex: "a && (b # c\n || d)" -> "a && b || d":
#                           check the context)
#   TRAILING-COMMA-DROPPED-SINGLE  a trailing comma was removed before ")" in a group of one element ("(x,)" is a
#                           list, "(x)" is not)
#   TRAILING-COMMA-ADDED-SINGLE  the same added ("(x)" -> "(x,)")
#   TYPE-ANGLE-SPACE        a "<" right after a type name (hash, list, a class name) got whitespace before it, or lost it
#   ANGLE-SPACE             the same after another word (ex: a comparison "a<b" -> "a < b")
#   SEMICOLON-ADDED         only ";" were added (an empty statement)
#   SEMICOLON-REMOVED       only ";" were removed
#   COMMENT-LOST            a comment of the original is not in the formatted file: the comments are compared by their
#                           text, with a space after the "#" or "#!" of a line comment and without the indentation of
#                           the lines of a block comment, as the formatter writes them, and by number
#   COMMENT-DUPLICATED      the formatted file has a comment more often than the original (compared the same way)
#   OTHER                   anything else
# Trailing commas that do not change the code (before "}" and "]", and before ")" in a group of several elements)
# are left out of the diff; a file whose number of them changed gets TRAILING-COMMA-DROPPED or TRAILING-COMMA-ADDED
# (with the numbers, no context).
# "{" and "}" are left out of the diff, as the formatter adds braces around the bodies of statements and removes
# them in "else { if ... }"; a file whose number of braces changed gets BRACES-ADDED or BRACES-REMOVED (with the
# numbers, no context).  A statement moved into or out of a block is therefore not detected here.
#
# usage: qfmt-token-diff.py <orig dir> <fmt dir> <file list (paths relative to the dirs)> [<jobs>]
# prints one line per file and class of change: "<class>\t<file>\t<number of changes>\t<first change in context>"
# (sorted by the caller), and exits 0

import collections
import difflib
import multiprocessing
import re
import sys

OPERATORS = sorted([
    "...", "..", "<=>", "===", "!==", ">>=", "<<=", "==", "!=", "<=", ">=", "<>", "=~", "!~", "&&", "||", "??", "?*",
    "?:", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "::", "->", "=>", "&&=", "||=", "??=", "?*=",
], key=len, reverse=True)

TYPE_WORDS = {"hash", "list", "reference", "softlist", "code", "object", "softhash", "set", "cast", "auto"}

REGEX_OPTS = "gimsxuU"


class Tok:
    __slots__ = ("text", "sp", "line", "before_brace", "glued")

    def __init__(self, text: str, sp: bool, line: int) -> None:
        self.text = text
        self.sp = sp
        self.line = line
        # True if a "}" (left out of the diff) follows
        self.before_brace = False
        # for "<": True if it follows a word without whitespace (type arguments: "hash<T>")
        self.glued = False

    def key(self) -> str:
        if self.text == "<":
            return "<" if self.glued else "< "
        return self.text


def lex_quoted(src: str, i: int, q: str) -> int:
    """returns the index after the closing quote of the string starting at src[i] == q; only double-quoted strings
    have escapes (single-quoted and backquoted strings have none in the scanner)"""
    n = len(src)
    i += 1
    while i < n:
        c = src[i]
        if c == "\\" and q == '"':
            i += 2
            continue
        if c == q:
            return i + 1
        i += 1
    return n


def lex_char_sq(src: str, i: int) -> int:
    """returns the index after the character literal body c'...' starting at src[i] == "'" (with escapes)"""
    n = len(src)
    i += 1
    while i < n:
        if src[i] == "\\":
            i += 2
            continue
        if src[i] == "'":
            return i + 1
        i += 1
    return n


REGEX_START = re.compile(r"(?:tr|s|x|m)?[/{]")


def lex_regex_part(src: str, i: int) -> int:
    """src[i] is the opening "/" or "{" of a part of a regex; returns the index after its end"""
    n = len(src)
    if src[i] == "/":
        i += 1
        while i < n and src[i] != "/":
            if src[i] == "\\":
                i += 1
            i += 1
        return i + 1
    depth = 0
    while i < n:
        c = src[i]
        if c == "\\":
            i += 2
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return n


def lex_regex(src: str, i: int) -> tuple:
    """src[i:] starts with a regex literal (/re/, m/re/, m{re}, s/a/b/, s{a}{b}, x/re/, x{re}, tr/a/b/, tr{a}{b});
    returns (end, token text); "m" is left out of the text, as /re/ and m/re/ are the same, and the option letters are
    sorted"""
    n = len(src)
    prefix = ""
    for p in ("tr", "s", "x", "m"):
        if src.startswith(p, i) and i + len(p) < n and src[i + len(p)] in "/{":
            prefix = p
            i += len(p)
            break
    parts = 2 if prefix in ("s", "tr") else 1
    start = i
    if src[i] == "/" and parts == 2:
        # s/a/b/: the second part starts at the closing / of the first
        i = lex_regex_part(src, i) - 1
        i = lex_regex_part(src, i)
    else:
        i = lex_regex_part(src, i)
        if parts == 2:
            while i < n and src[i] in " \t\r\n":
                i += 1
            if i < n and src[i] == "{":
                i = lex_regex_part(src, i)
    body = re.sub(r"\}\s+\{", "}{", src[start:i])
    j = i
    while j < n and src[j] in REGEX_OPTS:
        j += 1
    opts = "".join(sorted(src[i:j]))
    return j, ("" if prefix == "m" else prefix) + body + opts


def normalize_comment(text: str) -> str:
    """returns the text of a comment as the formatter may write it"""
    if text.startswith("/*"):
        # the lines of a block comment are reindented with the code
        return re.sub(r"[ \t]+\n", "\n", re.sub(r"\n[ \t]*", "\n", text))
    text = text.rstrip()
    if re.match(r"#[^!\s]", text):
        return "# " + text[1:]
    if re.match(r"#![^\s]", text):
        return "#! " + text[2:]
    return text


def tokenize(src: str, comments: list = None) -> list:
    """returns the code tokens of a source; its comments are appended to comments, if given, normalized"""
    toks = []
    i = 0
    n = len(src)
    line = 1
    sp = True
    while i < n:
        c = src[i]
        if c in " \t\r\n":
            if c == "\n":
                line += 1
            sp = True
            i += 1
            continue
        if c == "#":
            j = i
            while i < n and src[i] != "\n":
                i += 1
            if comments is not None:
                comments.append(normalize_comment(src[j:i]))
            sp = True
            continue
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            line += src.count("\n", i, j)
            if comments is not None:
                comments.append(normalize_comment(src[i:j]))
            i = j
            sp = True
            continue
        prev = toks[-1].text if toks else ""
        if prev in ("=~", "!~", "case") and REGEX_START.match(src, i):
            j, text = lex_regex(src, i)
            toks.append(Tok(text, sp, line))
            line += src.count("\n", i, j)
            i = j
            sp = False
            continue
        if c in "\"'`":
            j = lex_quoted(src, i, c)
            toks.append(Tok(src[i:j], sp, line))
            line += src.count("\n", i, j)
            i = j
            sp = False
            continue
        if c.isdigit():
            m = re.match(r"0[xX][0-9a-fA-F]+|\d+(?:\.\d+(?!\.))?(?:[eE][+-]?\d+)?[a-zA-Z]*", src[i:])
            text = m.group(0)
            toks.append(Tok(text, sp, line))
            i += len(text)
            sp = False
            continue
        if src.startswith("$#", i):
            toks.append(Tok("$#", sp, line))
            i += 2
            sp = False
            continue
        if c == "c" and i + 1 < n and src[i + 1] in "\"'":
            # a character literal: c"x" or c'x' (with escapes)
            j = lex_quoted(src, i + 1, '"') if src[i + 1] == '"' else lex_char_sq(src, i + 1)
            toks.append(Tok(src[i:j], sp, line))
            i = j
            sp = False
            continue
        if c.isalpha() or c in "_$":
            m = re.match(r"[A-Za-z_$][A-Za-z0-9_$]*", src[i:])
            text = m.group(0)
            toks.append(Tok(text, sp, line))
            i += len(text)
            sp = False
            continue
        for op in OPERATORS:
            if src.startswith(op, i):
                toks.append(Tok(op, sp, line))
                i += len(op)
                break
        else:
            t = Tok(c, sp, line)
            if c == "<" and not sp and toks and re.match(r"[A-Za-z_]", toks[-1].text):
                t.glued = True
            toks.append(t)
            i += 1
        sp = False
    return toks


def normalize(toks: list) -> list:
    rv = []
    for t in toks:
        if t.text == "?:":
            t = Tok("?*", t.sp, t.line)
        if t.text == "=~" and rv and rv[-1].text == "case":
            continue
        rv.append(t)
    return rv


def paren_encloses_range(toks: list, inserted: set) -> bool:
    """True if a "(" at an index in inserted encloses a ".." at its own depth"""
    for start in inserted:
        if toks[start].text != "(":
            continue
        depth = 0
        for k in range(start, len(toks)):
            t = toks[k].text
            if t in ("(", "[", "{"):
                depth += 1
            elif t in (")", "]", "}"):
                depth -= 1
                if depth == 0:
                    break
            elif t == ".." and depth == 1:
                return True
    return False


def context(toks: list, lo: int, hi: int) -> str:
    a = max(0, lo - 4)
    b = min(len(toks), hi + 4)
    return "".join((" " if t.sp else "") + t.text for t in toks[a:b]).strip()[:160]


def groups(keys: list) -> list:
    """splits a key sequence into statements ending with ";": returns a list of (start index, tuple of keys)"""
    rv = []
    start = 0
    for i, k in enumerate(keys):
        if k == ";":
            rv.append((start, tuple(keys[start:i + 1])))
            start = i + 1
    if start < len(keys):
        rv.append((start, tuple(keys[start:])))
    return rv


def diff_ops(ka: list, kb: list) -> list:
    """the non-equal opcodes of a token diff: first over statement groups, then over the tokens of each changed
    region, which keeps big files fast"""
    ga = groups(ka)
    gb = groups(kb)
    ops = []
    sm = difflib.SequenceMatcher(None, [g[1] for g in ga], [g[1] for g in gb], autojunk=False)
    for tag, g1, g2, h1, h2 in sm.get_opcodes():
        if tag == "equal":
            continue
        i1 = ga[g1][0] if g1 < len(ga) else len(ka)
        i2 = ga[g2][0] if g2 < len(ga) else len(ka)
        j1 = gb[h1][0] if h1 < len(gb) else len(kb)
        j2 = gb[h2][0] if h2 < len(gb) else len(kb)
        sub = difflib.SequenceMatcher(None, ka[i1:i2], kb[j1:j2], autojunk=False)
        for t, a1, a2, b1, b2 in sub.get_opcodes():
            if t != "equal":
                ops.append((t, i1 + a1, i1 + a2, j1 + b1, j1 + b2))
    return ops


# words before "(" that start an expression, not a call
EXPR_KEYWORDS = {
    "return", "throw", "case", "in", "elements", "keys", "exists", "delete", "remove", "shift", "pop", "chomp", "trim",
    "background", "foreach", "if", "while", "switch", "instanceof", "unshift", "push", "splice", "extract", "map",
    "select", "foldl", "foldr", "do", "for", "else", "on_exit", "on_success", "on_error",
}


def group_has_other_comma(keys: list, comma: int) -> bool:
    """True if the comma at index comma ends a bracket group that is not a list of one element: one that has another
    comma at its depth, the argument list of a call, or a hash ("k": v) (a ":" at its depth and no "?": a ternary
    operator)"""
    depth = 0
    colon = False
    question = False
    for k in range(comma - 1, -1, -1):
        t = keys[k]
        if t in (")", "]", "}"):
            depth += 1
        elif t in ("(", "[", "{"):
            if depth == 0:
                # the argument list of a call: "f(x,)" is "f(x)"
                if t == "(" and k > 0 and (keys[k - 1] in (")", "]")
                        or (re.match(r"[A-Za-z_]", keys[k - 1]) and keys[k - 1] not in EXPR_KEYWORDS)):
                    return True
                break
            depth -= 1
        elif depth == 0:
            if t == ",":
                return True
            if t == ":":
                colon = True
            elif t == "?":
                question = True
    return colon and not question


def matching_close(keys: list, start: int) -> int:
    """the index of the bracket that closes the one at start, or -1"""
    depth = 0
    for k in range(start, len(keys)):
        t = keys[k]
        if t in ("(", "[", "{"):
            depth += 1
        elif t in (")", "]", "}"):
            depth -= 1
            if depth == 0:
                return k
    return -1


def classify(a: list, ka: list, b: list, kb: list, op: tuple, closes_a: set, closes_b: set) -> str:
    """classifies a change; closes_a and closes_b collect the closing parentheses of the pairs whose opening one was
    classified already, so that the closing one is not counted again (returns "" for it)"""
    tag, i1, i2, j1, j2 = op
    da = ka[i1:i2]
    db = kb[j1:j2]
    if "..." in da and "..." not in db:
        return "VARARGS"
    if "!~" in da and i1 > 0 and ka[i1 - 1] == "case" and "!~" not in db:
        return "CASE-NOT-MATCH"
    if da and set(da) <= {"(", ")"} and set(db) <= {"(", ")"} or db and set(db) <= {"(", ")"} and set(da) <= {"(", ")"}:
        ins_b = {j for j in range(j1, j2) if kb[j] == "("}
        ins_a = {i for i in range(i1, i2) if ka[i] == "("}
        if da == ["(", ")"] and not db and i2 < len(ka) and ka[i2] == ";":
            return "EMPTY-INIT-DROPPED"
        if not ins_a and not ins_b and all(j in closes_b for j in range(j1, j2)) \
                and all(i in closes_a for i in range(i1, i2)):
            return ""
        closes_b.update(matching_close(kb, j) for j in ins_b)
        closes_a.update(matching_close(ka, i) for i in ins_a)
        if paren_encloses_range(b, ins_b) or paren_encloses_range(a, ins_a):
            return "PAREN-RANGE"
        return "PAREN-REMOVED" if ins_a and not ins_b else "PAREN-ADDED"
    # a removed or added comma before a "}" (the diff may align it with the comma before it: "a,}," -> "a},")
    if da == [","] and not db and (a[i1].before_brace or (i1 > 0 and ka[i1 - 1] == "," and a[i1 - 1].before_brace)):
        return "TRAILING-COMMA-DROPPED"
    if db == [","] and not da and (b[j1].before_brace or (j1 > 0 and kb[j1 - 1] == "," and b[j1 - 1].before_brace)):
        return "TRAILING-COMMA-ADDED"
    if da == [","] and not db and i2 < len(ka) and ka[i2] in (")", "]"):
        if ka[i2] == ")" and not group_has_other_comma(ka, i1):
            return "TRAILING-COMMA-DROPPED-SINGLE"
        return "TRAILING-COMMA-DROPPED"
    if db == [","] and not da and j2 < len(kb) and kb[j2] in (")", "]"):
        if kb[j2] == ")" and not group_has_other_comma(kb, j1):
            return "TRAILING-COMMA-ADDED-SINGLE"
        return "TRAILING-COMMA-ADDED"
    if set(da) <= {";"} and set(db) <= {";"}:
        return "SEMICOLON-ADDED" if len(db) > len(da) else "SEMICOLON-REMOVED"
    if (len(da) == len(db) and da and all(x.strip() == y.strip() for x, y in zip(da, db))
            and all(x.strip() in ("<", ">") for x, y in zip(da, db) if x != y)):
        # only the whitespace before < or > changed: look at the word before the nearest <
        k = i1
        while k > 0 and ka[k].strip() != "<":
            k -= 1
        word = ka[k - 1] if k > 0 else ""
        return "TYPE-ANGLE-SPACE" if word in TYPE_WORDS or word[:1].isupper() else "ANGLE-SPACE"
    return "OTHER"


def strip_trailing_commas(toks: list) -> tuple:
    """removes the trailing commas that do not change the code: before "}" and "]", and before ")" in a group of
    more than one element or a hash ("(x,)" is a list of one element, so that comma is kept); returns (tokens, number
    removed)"""
    keys = [t.text for t in toks]
    rv = []
    removed = 0
    for k, t in enumerate(toks):
        if t.text == "," and k + 1 < len(toks):
            nxt = keys[k + 1]
            if nxt in ("}", "]") or (nxt == ")" and group_has_other_comma(keys, k)):
                removed += 1
                continue
        rv.append(t)
    return rv, removed


def strip_braces(toks: list) -> list:
    rv = []
    for t in toks:
        if t.text in ("{", "}"):
            if t.text == "}" and rv:
                rv[-1].before_brace = True
            continue
        rv.append(t)
    return rv


def compare(orig: str, fmt: str) -> list:
    """returns a list of (class, number of changes, first context) for the classes of the changes, empty if none"""
    comments_a = []
    comments_b = []
    a = normalize(tokenize(orig, comments_a))
    b = normalize(tokenize(fmt, comments_b))
    found = {}
    # a comment is kept if the formatted file has at least as many comments with its text
    have = collections.Counter(comments_b)
    lost = collections.Counter(comments_a) - have
    if lost:
        first = min(lost, key=comments_a.index)
        found["COMMENT-LOST"] = [sum(lost.values()), "(%d of %d) %s" % (lost[first], lost[first] + have[first],
                                                                       first[:80])]
    extra = collections.Counter(comments_b) - collections.Counter(comments_a)
    if extra:
        first = min(extra, key=comments_b.index)
        found["COMMENT-DUPLICATED"] = [sum(extra.values()), "(%d more than %d) %s" % (
            extra[first], have[first] - extra[first], first[:80])]
    # braces are compared by number only: the formatter adds braces around the bodies of statements
    na = sum(1 for t in a if t.text in ("{", "}"))
    nb = sum(1 for t in b if t.text in ("{", "}"))
    if na != nb:
        found["BRACES-ADDED" if nb > na else "BRACES-REMOVED"] = [abs(nb - na), "(number of braces: %d -> %d)" % (na, nb)]
    a, ca = strip_trailing_commas(a)
    b, cb = strip_trailing_commas(b)
    if ca != cb:
        found["TRAILING-COMMA-DROPPED" if ca > cb else "TRAILING-COMMA-ADDED"] = [
            abs(ca - cb), "(number of trailing commas: %d -> %d)" % (ca, cb)]
    a = strip_braces(a)
    b = strip_braces(b)
    ka = [t.key() for t in a]
    kb = [t.key() for t in b]
    closes_a = set()
    closes_b = set()
    for op in diff_ops(ka, kb):
        cls = classify(a, ka, b, kb, op, closes_a, closes_b)
        if not cls:
            continue
        if cls in found:
            found[cls][0] += 1
            continue
        tag, i1, i2, j1, j2 = op
        line = a[i1].line if i1 < len(a) else (a[-1].line if a else 0)
        found[cls] = [1, "line %d: orig: %s || fmt: %s" % (line, context(a, i1, i2), context(b, j1, j2))]
    return [(cls, v[0], v[1]) for cls, v in sorted(found.items())]


def compare_file(args: tuple) -> str:
    odir, fdir, f = args
    try:
        with open(odir + "/" + f, encoding="utf-8", errors="surrogateescape") as fh:
            o = fh.read()
        with open(fdir + "/" + f, encoding="utf-8", errors="surrogateescape") as fh:
            m = fh.read()
    except OSError as e:
        return "READ-ERROR\t%s\t%s" % (f, e)
    return "\n".join("%s\t%s\t%d\t%s" % (cls, f, n, ctx.replace("\t", " ").replace("\n", "\\n"))
                     for cls, n, ctx in compare(o, m))


def main() -> int:
    if len(sys.argv) not in (4, 5):
        sys.stderr.write("usage: qfmt-token-diff.py <orig dir> <fmt dir> <file list> [<jobs>]\n")
        return 2
    odir, fdir, flist = sys.argv[1:4]
    jobs = int(sys.argv[4]) if len(sys.argv) == 5 else 1
    with open(flist, encoding="utf-8") as fl:
        files = [(odir, fdir, f.strip()) for f in fl if f.strip()]
    with multiprocessing.Pool(max(1, jobs)) as pool:
        for line in pool.imap_unordered(compare_file, files, chunksize=4):
            if line:
                print(line, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
