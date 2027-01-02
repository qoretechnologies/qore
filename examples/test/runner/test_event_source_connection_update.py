#!/usr/bin/env python3
"""Every concrete event-source AbstractDataProvider in qlib has an explicit connection-update classification.

Enforces that every concrete Observable / DelayedObservable / supports_observable AbstractDataProvider subclass
in qlib/ is listed in event-source-connection-update.txt with one of:

  swap      - swaps the connection client in place (opts in via getUpdateConnectionUnsupportedReasonImpl() -> NOTHING
              and implements updateConnectionObjects() / updateConnectionObjectsImpl())
  webhook   - refuses with UPDATE-CONNECTION-UNSUPPORTED reason "webhook"
  position  - refuses with UPDATE-CONNECTION-UNSUPPORTED reason "position"
  client    - refuses with UPDATE-CONNECTION-UNSUPPORTED reason "client"
  no-client - holds no connection client (opts in via NOTHING without an updateConnectionObjects implementation)

Any new event-source class added to qlib/ fails this test until it is explicitly classified and its code matches
that classification.

Also enforces the comparison of sign-ins (see AbstractDataProvider::setConnectionSignIn()) in all of qlib/:

  - every updateConnectionObjects() takes the mark of the sign-in, and calls checkConnectionSignIn() with it before it
    assigns anything or looks at the type of the new client
  - only AbstractDataProvider implements updateConnectionToken(), which compares the marks
  - only implementations of updateConnectionTokenImpl(), which that method calls, give a client a token with
    updateToken(), and they ask it to keep a newer one

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"
CLASSIFICATION_FILE = Path(__file__).resolve().parent / "event-source-connection-update.txt"

VALID_GROUPS = ("swap", "webhook", "position", "client", "no-client")
CLASS_RE = re.compile(r"public\s+class\s+(\w+)(?:\s+inherits\s+([^{]+))?\s*\{")
UCUR_RE = re.compile(
    r"getUpdateConnectionUnsupportedReasonImpl\s*\(\s*\)\s*\{\s*"
    r"return\s+(NOTHING|UCUR_CLIENT|UCUR_POSITION|UCUR_WEBHOOK)\s*;",
    re.S,
)
ENTRY_RE = re.compile(r"^(swap|webhook|position|client|no-client)\s+([A-Za-z0-9_]+)::([A-Za-z0-9_]+)$")
UPDATE_OBJECTS_RE = re.compile(r"(?<![\w.:&])updateConnectionObjects\s*\(([^()]*)\)\s*\{")
UPDATE_TOKEN_RE = re.compile(r"(?<![\w.:])updateConnectionToken\s*\([^()]*\)\s*\{")
UPDATE_TOKEN_IMPL_RE = re.compile(r"\bupdateConnectionTokenImpl\s*\([^()]*\)\s*\{")
CLIENT_UPDATE_RE = re.compile(r"\.\s*updateToken\s*\(")
OWNER_CHECK_RE = re.compile(r"\b(?:SandboxManager::checkObjectOwnedByCaller|check_caller_file_access)\s*\(")
# the clients, whose methods call each other
CLIENT_MODULES = ("RestClient.qm", "RestClientIo.qm")


def _skip_regex_after_match_op(src: str, i: int) -> int:
    """If src[i] == '/' follows '=~' or '!~', returns the index after the closing '/'; otherwise returns i."""
    j = i - 1
    while j >= 0 and src[j] in " \t":
        j -= 1
    if j < 1 or src[j - 1:j + 1] not in ("=~", "!~"):
        return i
    n = len(src)
    k = i + 1
    while k < n:
        if src[k] == "\\":
            k += 2
            continue
        if src[k] == "/":
            return k + 1
        k += 1
    return n


def strip_comments_and_strings(src: str) -> str:
    """Replaces Qore comments with whitespace and string/regex contents with empty delimiters, preserving `$#`."""
    out = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            j = n if end == -1 else end + 2
            out.append("\n" * src[i:j].count("\n"))
            i = j
            continue
        if c == "/":
            j = _skip_regex_after_match_op(src, i)
            if j > i:
                out.append("//")
                i = j
                continue
        if c == "#" and (i == 0 or src[i - 1] != "$"):
            end = src.find("\n", i)
            i = n if end == -1 else end
            continue
        if c in ('"', "'"):
            q = c
            i += 1
            while i < n:
                if src[i] == "\\":
                    i += 2
                    continue
                if src[i] == q:
                    i += 1
                    break
                i += 1
            out.append(q + q)
            continue
        out.append(c)
        i += 1
    return "".join(out)


def find_class_bodies(src: str):
    """Yields (class_name, direct_base_short_names, class_body_text) for every public class in src."""
    n = len(src)
    for m in CLASS_RE.finditer(src):
        line_start = src.rfind("\n", 0, m.start()) + 1
        prefix = src[line_start:m.start()]
        if re.search(r"(?<!\$)#", prefix) or "/*" in prefix or prefix.lstrip().startswith("*"):
            continue
        name = m.group(1)
        bases_raw = m.group(2) or ""
        bases = [b.strip().split()[-1].split("::")[-1] for b in bases_raw.split(",") if b.strip()]
        i = m.end() - 1
        depth = 0
        while i < n:
            c = src[i]
            if c == "/" and i + 1 < n and src[i + 1] == "*":
                end = src.find("*/", i + 2)
                i = n if end == -1 else end + 2
                continue
            if c == "/":
                j = _skip_regex_after_match_op(src, i)
                if j > i:
                    i = j
                    continue
            if c == "#" and (i == 0 or src[i - 1] != "$"):
                end = src.find("\n", i)
                i = n if end == -1 else end + 1
                continue
            if c in ('"', "'"):
                q = c
                i += 1
                while i < n:
                    if src[i] == "\\":
                        i += 2
                        continue
                    if src[i] == q:
                        i += 1
                        break
                    i += 1
                continue
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    yield name, bases, src[m.start():i + 1]
                    break
            i += 1


def extract_methods(body: str):
    """Returns (abstract_method_names, concrete_method_names) declared directly inside a class body."""
    body_cs = strip_comments_and_strings(body)
    abs_m = set()
    def_m = set()
    i = body_cs.find("{") + 1
    n = len(body_cs)
    depth = 1
    stmt_start = i
    skip_names = {"if", "while", "for", "foreach", "switch", "catch", "public", "private", "static",
                  "constructor", "destructor", "copy"}
    while i < n:
        c = body_cs[i]
        if c == "{":
            if depth == 1:
                hdr = body_cs[stmt_start:i].strip()
                if "(" in hdr and ")" in hdr:
                    ang = 0
                    p_open = -1
                    for k, ch in enumerate(hdr):
                        if ch == "<":
                            ang += 1
                        elif ch == ">":
                            ang = max(0, ang - 1)
                        elif ch == "(" and ang == 0:
                            p_open = k
                            break
                    if p_open != -1:
                        m2 = re.search(r"(\w+)\s*$", hdr[:p_open])
                        if m2 and m2.group(1) not in skip_names:
                            def_m.add(m2.group(1))
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 1:
                stmt_start = i + 1
        elif c == ";" and depth == 1:
            stmt = body_cs[stmt_start:i].strip()
            if re.search(r"\babstract\b", stmt) and "(" in stmt:
                ang = 0
                p_open = -1
                for k, ch in enumerate(stmt):
                    if ch == "<":
                        ang += 1
                    elif ch == ">":
                        ang = max(0, ang - 1)
                    elif ch == "(" and ang == 0:
                        p_open = k
                        break
                if p_open != -1:
                    m2 = re.search(r"(\w+)\s*$", stmt[:p_open])
                    if m2:
                        abs_m.add(m2.group(1))
            stmt_start = i + 1
        i += 1
    return abs_m, def_m


def scan_qlib(qlib_dir: Path):
    """Scans a qlib directory and returns ({ 'Module::Class': group }, scan_errors) for concrete event sources."""
    classes = {}
    scan_errors = []
    for path in sorted(qlib_dir.rglob("*")):
        if path.suffix not in (".qc", ".qm") or not path.is_file():
            continue
        rel = path.relative_to(qlib_dir)
        mod = rel.parts[0]
        if mod.endswith(".qm"):
            mod = mod[:-3]
        src = path.read_text(encoding="utf-8", errors="replace")
        for name, bases, body in find_class_bodies(src):
            abs_m, def_m = extract_methods(body)
            body_nc = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
            body_nc = re.sub(r"(?<!\$)#[^\n]*", "", body_nc)
            supp_obs = bool(re.search(r'"supports_observable"\s*:\s*True', body_nc))
            um = UCUR_RE.search(body_nc)
            own_ucur = um.group(1) if um else None
            if (
                name != "AbstractDataProvider"
                and "getUpdateConnectionUnsupportedReasonImpl" in def_m
                and own_ucur is None
            ):
                scan_errors.append(
                    f"{mod}::{name} defines getUpdateConnectionUnsupportedReasonImpl() whose body does not "
                    f"match a static return of NOTHING or UCUR_*"
                )
            has_update_impl = bool(re.search(r"\bupdateConnectionObjects(?:Impl)?\s*\(", body_nc))
            classes[name] = {
                "mod": mod,
                "bases": bases,
                "abs_methods": abs_m,
                "def_methods": def_m,
                "supp_obs": supp_obs,
                "own_ucur": own_ucur,
                "has_update_impl": has_update_impl,
            }

    memo_mro = {}

    def mro(cls_name):
        if cls_name in memo_mro:
            return memo_mro[cls_name]
        memo_mro[cls_name] = []
        res = [cls_name]
        if cls_name in classes:
            for base in classes[cls_name]["bases"]:
                for anc in mro(base):
                    if anc not in res:
                        res.append(anc)
        memo_mro[cls_name] = res
        return res

    def is_abstract(cls_name):
        req, have = set(), set()
        for anc in mro(cls_name):
            if anc in classes:
                req |= classes[anc]["abs_methods"]
                have |= classes[anc]["def_methods"]
        return bool(req - have)

    def effective_ucur(cls_name):
        for anc in mro(cls_name):
            if anc in classes and classes[anc]["own_ucur"] is not None:
                return classes[anc]["own_ucur"]
        return "UCUR_CLIENT"

    def has_update_impl(cls_name):
        for anc in mro(cls_name):
            if anc in classes and anc != "AbstractDataProvider" and classes[anc]["has_update_impl"]:
                return True
        return False

    discovered = {}
    for cls_name in sorted(classes):
        chain = mro(cls_name)
        if "AbstractDataProvider" not in chain or is_abstract(cls_name):
            continue
        is_obs = (
            "Observable" in chain
            or "DelayedObservable" in chain
            or any(classes[a]["supp_obs"] for a in chain if a in classes)
        )
        if not is_obs:
            continue
        u = effective_ucur(cls_name)
        if u == "NOTHING":
            grp = "swap" if has_update_impl(cls_name) else "no-client"
        elif u == "UCUR_WEBHOOK":
            grp = "webhook"
        elif u == "UCUR_POSITION":
            grp = "position"
        else:
            grp = "client"
        discovered[f"{classes[cls_name]['mod']}::{cls_name}"] = grp
    return discovered, scan_errors


def logger_not_after_store(qlib_dir: Path):
    """Returns the updateConnectionObjectsImpl() methods that do not give the new client its logger after storing it.

    A method without a recognized store is returned too; only the base method stores nothing.
    """
    found = []
    for path in sorted(list(qlib_dir.rglob("*.qc")) + list(qlib_dir.rglob("*.qm"))):
        text = path.read_text(encoding="utf-8")
        if path.name == "AbstractDataProvider.qc" or "updateConnectionObjectsImpl(" not in text:
            continue
        code = strip_comments_and_strings(text)
        for part in re.split(r"\bupdateConnectionObjectsImpl\s*\((?=[^)]*\)\s*\{)", code)[1:]:
            body = part.split("\n    }\n", 1)[0]
            stores = [m.start() for m in re.finditer(r"\brest\s*=[^=]", body)]
            loggers = [m.start() for m in re.finditer(r"\b(?:setLogger(?:Of)?|syncLazyClientLogger)\s*\(", body)]
            if not stores or not loggers or loggers[0] < stores[-1]:
                found.append(path.name)
    return found


def poll_client_faults(qlib_dir: Path):
    """Returns the files with a runWithRestSnapshot() method that does not keep the client of the look as the framework
    expects it: in the member active_poll_rest (AbstractDataProvider::ActivePollRestMemberName), which is emptied when
    the look ends, also after an error."""
    found = []
    for path in sorted(list(qlib_dir.rglob("*.qc")) + list(qlib_dir.rglob("*.qm"))):
        text = path.read_text(encoding="utf-8")
        if "runWithRestSnapshot" not in text:
            continue
        code = strip_comments_and_strings(text)
        for part in re.split(r"\brunWithRestSnapshot\s*\((?=\s*code\b[^)]*\)\s*\{)", code)[1:]:
            body = part.split("\n    }\n", 1)[0]
            if not re.search(r"\bactive_poll_rest\s*=[^=][^;]*;\s*on_exit\s+remove\s+active_poll_rest\s*;", body):
                found.append(path.name)
    return found


def load_classification(path: Path):
    """Parses a classification file, returning (mapping, parse_errors)."""
    mapping = {}
    errors = []
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        m = ENTRY_RE.match(line)
        if not m:
            errors.append(f"{path.name}:{lineno}: malformed entry: {raw!r}")
            continue
        grp, mod, cls_name = m.group(1), m.group(2), m.group(3)
        key = f"{mod}::{cls_name}"
        if key in mapping:
            errors.append(f"{path.name}:{lineno}: duplicate entry for {key}")
            continue
        mapping[key] = grp
    return mapping, errors


def check_classification(qlib_dir: Path, class_file: Path):
    """Returns a list of error strings comparing scanned qlib event sources against class_file."""
    expected, errors = load_classification(class_file)
    actual, scan_errors = scan_qlib(qlib_dir)
    errors.extend(scan_errors)

    for key in sorted(set(actual) - set(expected)):
        errors.append(
            f"unclassified concrete event-source class {key} (code classifies as {actual[key]!r}); "
            f"add it to {class_file.name}"
        )
    for key in sorted(set(expected) - set(actual)):
        errors.append(f"stale entry {key} in {class_file.name} (no matching concrete event source in qlib)")
    for key in sorted(set(actual) & set(expected)):
        if actual[key] != expected[key]:
            errors.append(
                f"classification mismatch for {key}: listed as {expected[key]!r} in {class_file.name}, "
                f"but code implements {actual[key]!r}"
            )
    return errors


def get_block(src: str, start: int):
    """Returns the text from the brace at start to its closing brace; comments and strings must be stripped."""
    depth = 0
    for i in range(start, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if not depth:
                return src[start:i + 1]
    return src[start:]


def get_args(src: str, start: int):
    """Returns the arguments of the call whose opening parenthesis is at start; strings must be stripped."""
    args = [""]
    depth = 0
    for c in src[start:]:
        if c in "([{":
            depth += 1
            if depth == 1:
                continue
        elif c in ")]}":
            depth -= 1
            if not depth:
                break
        if c == "," and depth == 1:
            args.append("")
        else:
            args[-1] += c
    return [a.strip() for a in args]


def check_sign_in(qlib_dir: Path):
    """Returns (error strings, number of updateConnectionObjects() methods, number of client updates) for qlib_dir."""
    errors = []
    methods = 0
    updates = 0
    for path in sorted(qlib_dir.rglob("*")):
        if path.suffix not in (".qc", ".qm") or not path.is_file():
            continue
        raw = path.read_text(encoding="utf-8", errors="replace")
        if "updateConnection" not in raw and "updateToken" not in raw:
            continue
        rel = path.relative_to(qlib_dir)
        src = strip_comments_and_strings(raw)
        for m in UPDATE_OBJECTS_RE.finditer(src):
            methods += 1
            where = f"{rel}:{src.count(chr(10), 0, m.start()) + 1}: updateConnectionObjects()"
            params = [p.strip() for p in m.group(1).split(",")]
            if len(params) != 3 or params[2] != "*string sign_in":
                errors.append(f"{where} does not take \"*string sign_in\" as its third argument")
                continue
            before, call, _ = get_block(src, m.end() - 1).partition("checkConnectionSignIn(sign_in);")
            if not call:
                errors.append(f"{where} does not call checkConnectionSignIn(sign_in)")
            elif before.count("{") - before.count("}") != 1:
                errors.append(f"{where} calls checkConnectionSignIn(sign_in) only under a condition")
            elif not before.rstrip().endswith((";", "}")):
                errors.append(f"{where} calls checkConnectionSignIn(sign_in) only under a condition")
            elif not any(before[:c.start()].count("{") - before[:c.start()].count("}") == 1
                         and before[:c.start()].rstrip().endswith(("{", ";", "}"))
                         for c in OWNER_CHECK_RE.finditer(before)):
                errors.append(f"{where} does not always check its caller before checkConnectionSignIn(sign_in)")
            elif re.search(r"\b(?:return|remove|delete)\b", before):
                errors.append(f"{where} can end or change something before checkConnectionSignIn(sign_in)")
            elif re.search(r"\.\s*\w+\s*\(|(?:^|[;{}])\s*(?!if\b|check_caller_file_access\b)\w+\s*\(", before):
                errors.append(f"{where} calls a method before checkConnectionSignIn(sign_in)")
            elif re.search(r"[^=!<>]=[^=]|\binstanceof\b", before):
                errors.append(f"{where} assigns something or checks a type before checkConnectionSignIn(sign_in)")
        if path.name != "AbstractDataProvider.qc":
            for m in UPDATE_TOKEN_RE.finditer(src):
                errors.append(f"{rel}:{src.count(chr(10), 0, m.start()) + 1}: updateConnectionToken() is implemented "
                    "outside of AbstractDataProvider; implement updateConnectionTokenImpl()")
        if path.name in CLIENT_MODULES:
            continue
        impl = [(m.start(), m.end() + len(get_block(src, m.end() - 1))) for m in UPDATE_TOKEN_IMPL_RE.finditer(src)]
        for m in CLIENT_UPDATE_RE.finditer(src):
            updates += 1
            where = f"{rel}:{src.count(chr(10), 0, m.start()) + 1}: updateToken()"
            if not any(a <= m.start() < b for a, b in impl):
                errors.append(f"{where} is called outside of updateConnectionTokenImpl()")
            args = get_args(src, m.end() - 1)
            if len(args) != 5 or args[4] != "True":
                errors.append(f"{where} is called without the fifth argument True")
    return errors, methods, updates


class EventSourceConnectionUpdateTest(unittest.TestCase):
    def test_sign_in_is_compared(self):
        errors, methods, updates = check_sign_in(QLIB)
        self.assertEqual([], errors, "\n".join(errors))
        # the base class and the four modules with a method of their own
        self.assertGreaterEqual(methods, 5)
        self.assertGreater(updates, 60)

    def test_planted_faults_sign_in(self):
        good = ("updateConnectionObjects(object conn, object connobj, *string sign_in) {\n"
                "    SandboxManager::checkObjectOwnedByCaller(self, \"x = y\"); # a = b\n"
                "    if (a == b) { throw \"X\"; }\n"
                "    checkConnectionSignIn(sign_in);\n    client = connobj;\n}\n"
                "private bool updateConnectionTokenImpl(hash<auto> info) {\n"
                "    return rest.updateToken(info.token_type, info.token, info.refresh_token,\n"
                "        info.token_expiry, True);\n}\n")
        call = "    checkConnectionSignIn(sign_in);\n"
        owner = "    SandboxManager::checkObjectOwnedByCaller(self, \"x = y\"); # a = b\n"
        cases = (
            (None, None, None),
            (", *string sign_in)", ")", "third argument"),
            (call, "", "does not call"),
            (call + "    client = connobj;\n", "    client = connobj;\n" + call, "assigns something"),
            (call, "    if (!(connobj instanceof X)) { throw \"X\"; }\n" + call, "assigns something"),
            (call, "    if (sign_in) {\n    " + call + "    }\n", "only under a condition"),
            (call, "    if (sign_in)\n    " + call, "only under a condition"),
            (call, "    if (!exists sign_in) {\n        return;\n    }\n" + call, "can end or change something"),
            (call, "    remove client;\n" + call, "can end or change something"),
            (call, "    poller.setPath(x);\n" + call, "calls a method"),
            (call, "    setPath(x);\n" + call, "calls a method"),
            (owner, "    if (exists sign_in) {\n    " + owner + "    }\n", "does not always check its caller"),
            (owner, "", "does not always check its caller"),
            (", True)", ")", "without the fifth argument"),
            ("info.token_expiry, True)", "now())", "without the fifth argument"),
            (", True)", ", False)", "without the fifth argument"),
            ("bool updateConnectionTokenImpl(", "bool other(", "outside of updateConnectionTokenImpl()"),
            ("bool updateConnectionTokenImpl(", "bool updateConnectionToken(", "outside of AbstractDataProvider"),
        )
        for old, new, error in cases:
            with self.subTest(error=error, new=new), tempfile.TemporaryDirectory() as td:
                src = good
                if old:
                    self.assertEqual(1, good.count(old))
                    src = good.replace(old, new)
                (Path(td) / "Mod.qm").write_text("class X {\n" + src + "}\n", encoding="utf-8")
                errors = check_sign_in(Path(td))[0]
                if error:
                    self.assertTrue(any(error in e for e in errors), errors)
                else:
                    self.assertEqual([], errors)

    def test_qlib_matches_classification_file(self):
        errors = check_classification(QLIB, CLASSIFICATION_FILE)
        self.assertEqual([], errors, "\n".join(errors))

    def test_new_client_gets_its_logger_after_it_is_stored(self):
        self.assertEqual([], logger_not_after_store(QLIB))
        store = "        rest = r;\n"
        sync = "        syncLazyClientLogger(r, NOTHING, True);\n"
        old = "        Logger::LoggerWrapper::setLoggerOf(r, l, self);\n"
        with tempfile.TemporaryDirectory() as tmp:
            for head, body, expected in (
                ("private ", store + sync, []),
                ("private ", sync + store, ["A.qc"]),
                ("private ", old + store, ["A.qc"]),
                ("private ", old + store + sync, ["A.qc"]),
                ("private ", store, ["A.qc"]),
                ("private ", "        client = r;\n" + sync, ["A.qc"]),
                ("private:internal ", old + store, ["A.qc"]),
            ):
                with self.subTest(head=head, body=body):
                    Path(tmp, "A.qc").write_text(
                        "class A {\n    " + head + "updateConnectionObjectsImpl(object conn, object connobj) {\n"
                        + body + "    }\n}\n", encoding="utf-8")
                    self.assertEqual(expected, logger_not_after_store(Path(tmp)))

    def test_client_of_a_look_has_the_name_that_the_framework_reads(self):
        source = (QLIB / "DataProvider" / "AbstractDataProvider.qc").read_text(encoding="utf-8")
        self.assertIn('const string ActivePollRestMemberName = "active_poll_rest";', source)
        self.assertEqual([], poll_client_faults(QLIB))
        # the methods are found
        self.assertGreater(sum("runWithRestSnapshot(code" in p.read_text(encoding="utf-8")
                               for p in QLIB.rglob("*.qc")), 20)
        with tempfile.TemporaryDirectory() as tmp:
            for body, expected in (
                ("active_poll_rest = getRestClient();\n on_exit remove active_poll_rest;\n return call();", []),
                ("poll_client = getRestClient();\n on_exit remove poll_client;\n return call();", ["A.qc"]),
                ("active_poll_rest = getRestClient();\n return call();", ["A.qc"]),
                ("active_poll_rest = getRestClient();\n auto v = call();\n remove active_poll_rest;\n return v;",
                    ["A.qc"]),
            ):
                with self.subTest(body=body):
                    Path(tmp, "A.qc").write_text(
                        "class A {\n    private auto runWithRestSnapshot(code call) {\n        " + body
                        + "\n    }\n}\n", encoding="utf-8")
                    self.assertEqual(expected, poll_client_faults(Path(tmp)))

    def test_planted_fault_unclassified_event_source_fails(self):
        with tempfile.TemporaryDirectory() as td:
            qdir = Path(td) / "qlib"
            (qdir / "DataProvider").mkdir(parents=True)
            (qdir / "DataProvider" / "AbstractDataProvider.qc").write_text(
                "public class AbstractDataProvider { abstract string getName(); }\n"
                "public class Observable {}\n",
                encoding="utf-8",
            )
            (qdir / "MyMod").mkdir()
            (qdir / "MyMod" / "MyWatch.qc").write_text(
                "public class MyNewWatch inherits AbstractDataProvider, Observable {\n"
                "    string getName() { return \"w\"; }\n"
                "}\n",
                encoding="utf-8",
            )
            cfile = Path(td) / "classification.txt"
            cfile.write_text("# empty\n", encoding="utf-8")
            errors = check_classification(qdir, cfile)
            self.assertEqual(1, len(errors))
            self.assertIn("unclassified concrete event-source class MyMod::MyNewWatch", errors[0])

    def test_planted_fault_mismatched_group_fails(self):
        with tempfile.TemporaryDirectory() as td:
            qdir = Path(td) / "qlib"
            (qdir / "DataProvider").mkdir(parents=True)
            (qdir / "DataProvider" / "AbstractDataProvider.qc").write_text(
                "public class AbstractDataProvider { abstract string getName(); }\n"
                "public class Observable {}\n",
                encoding="utf-8",
            )
            (qdir / "MyMod").mkdir()
            (qdir / "MyMod" / "MyEvent.qc").write_text(
                "public class MyHook inherits AbstractDataProvider, Observable {\n"
                "    string getName() { return \"h\"; }\n"
                "    private *string getUpdateConnectionUnsupportedReasonImpl() { return UCUR_POSITION; }\n"
                "}\n"
                "public class MyFakeSwap inherits AbstractDataProvider, Observable {\n"
                "    string getName() { return \"s\"; }\n"
                "    private *string getUpdateConnectionUnsupportedReasonImpl() { return NOTHING; }\n"
                "}\n",
                encoding="utf-8",
            )
            cfile = Path(td) / "classification.txt"
            cfile.write_text(
                "webhook MyMod::MyHook\n"
                "swap MyMod::MyFakeSwap\n"
                "client MyMod::DeletedClass\n",
                encoding="utf-8",
            )
            errors = check_classification(qdir, cfile)
            self.assertEqual(3, len(errors), errors)
            self.assertTrue(any("MyMod::MyHook" in e and "'webhook'" in e and "'position'" in e for e in errors))
            self.assertTrue(any("MyMod::MyFakeSwap" in e and "'swap'" in e and "'no-client'" in e for e in errors))
            self.assertTrue(any("stale entry MyMod::DeletedClass" in e for e in errors))

    def test_qore_loop_index_dollar_hash_does_not_truncate_class(self):
        with tempfile.TemporaryDirectory() as td:
            qdir = Path(td) / "qlib"
            (qdir / "DataProvider").mkdir(parents=True)
            (qdir / "DataProvider" / "AbstractDataProvider.qc").write_text(
                "public class AbstractDataProvider { abstract string getName(); }\n"
                "public class Observable {}\n",
                encoding="utf-8",
            )
            (qdir / "MyMod").mkdir()
            (qdir / "MyMod" / "DollarHash.qc").write_text(
                "public class DollarHashWatch inherits AbstractDataProvider, Observable {\n"
                "    string getName() { return \"d\"; }\n"
                "    private foo(list<auto> xs) { foreach auto x in (xs) { if (x == $#) { int y = $#; } } }\n"
                "    private *string getUpdateConnectionUnsupportedReasonImpl() { return UCUR_POSITION; }\n"
                "}\n",
                encoding="utf-8",
            )
            cfile = Path(td) / "classification.txt"
            cfile.write_text("position MyMod::DollarHashWatch\n", encoding="utf-8")
            self.assertEqual([], check_classification(qdir, cfile))

    def test_planted_fault_unrecognized_ucur_body_fails(self):
        with tempfile.TemporaryDirectory() as td:
            qdir = Path(td) / "qlib"
            (qdir / "DataProvider").mkdir(parents=True)
            (qdir / "DataProvider" / "AbstractDataProvider.qc").write_text(
                "public class AbstractDataProvider { abstract string getName(); }\n"
                "public class Observable {}\n",
                encoding="utf-8",
            )
            (qdir / "MyMod").mkdir()
            (qdir / "MyMod" / "DynamicUcur.qc").write_text(
                "public class BaseWatch inherits AbstractDataProvider, Observable {\n"
                "    private *string getUpdateConnectionUnsupportedReasonImpl() { return UCUR_POSITION; }\n"
                "}\n"
                "public class DynamicWatch inherits BaseWatch {\n"
                "    string getName() { return \"dyn\"; }\n"
                "    private *string getUpdateConnectionUnsupportedReasonImpl() {\n"
                "        return \"position\";\n"
                "    }\n"
                "}\n",
                encoding="utf-8",
            )
            cfile = Path(td) / "classification.txt"
            cfile.write_text("position MyMod::DynamicWatch\n", encoding="utf-8")
            errors = check_classification(qdir, cfile)
            self.assertEqual(1, len(errors), errors)
            self.assertIn("MyMod::DynamicWatch", errors[0])
            self.assertIn("getUpdateConnectionUnsupportedReasonImpl()", errors[0])


if __name__ == "__main__":
    unittest.main()
