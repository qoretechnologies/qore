#!/usr/bin/env python3
"""Every data provider class in qlib that holds a REST client gives it its logger with
LoggerWrapper::setLoggerAndGiveTo() (qore#10282).

A class of a data provider module (or RestSchemaActions) that inherits LoggerWrapper (directly or through
AbstractDataProvider) and holds one or more REST client members (directly or inherited from a base class) must
reach a setLogger() method (not LoggerWrapper::setLogger() itself) that:
- calls LoggerWrapper::setLoggerAndGiveTo() (all-or-nothing, rather than separate setLoggerOf() calls); and
- passes every effective REST client member of the class (direct and inherited, except members listed in
  INTENDED_UNFORWARDED_MEMBERS) in the target list argument of setLoggerAndGiveTo() (directly, or through a local
  snapshot variable initialized directly from that member before the call).

Classes listed in INTENDED_CLASSES intentionally leave their client's logger unchanged (for example,
GenericApiCallProvider wraps a caller-owned client).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

CLASS_RE = re.compile(
    r"^[ \t]*(?:(?:public|final|abstract)\s+)*class\s+([\w:]+)\s*(?:inherits\s+([^{]*))?\{",
    re.M,
)
CLIENT_TYPE = r"(?:[\w:]*(?:RestClientIo|AbstractRestClient|\bRestClient))"
MEMBER_RE = re.compile(
    r"^[ \t]*(?:transient\s+)?\*?(?:%s|(?:hash<string,\s*\*?%s>|(?:soft)?list<\*?%s>))\s+(\w+)\s*(?:\(\)|=[^;]*)?;"
    % ((CLIENT_TYPE,) * 3),
    re.M,
)
SET_LOGGER_DEF_RE = re.compile(
    r"^[ \t]*(?:(?:public|private(?::internal|:hierarchy)?|synchronized|final|nothing)\s+)*setLogger\s*\([^)]*\)\s*\{",
    re.M,
)
GIVE_AND_SET_RE = re.compile(r"(?<![\w.])(?:(?:Logger::)?LoggerWrapper::)?setLoggerAndGiveTo\s*\(")
#: simple local snapshot declaration before setLoggerAndGiveTo(): e.g. "*RestClientIo cur_api = api_rest;"
FINAL_GETTER_RE = re.compile(r"\bfinal\s+private\s+[^;{}()]*?\b(\w+)\(\)\s*\{\s*return\s+(\w+);\s*\}")
LOCAL_SNAPSHOT_RE = re.compile(
    r"^[ \t]*(?:[\w:*<>, \t]+?)\s+(\w+)\s*=\s*(?:self\.)?(\w+)\s*;",
    re.M,
)
IDENT_RE = re.compile(r"\b(\w+)\b")
REGEX_OP_RE = re.compile(r"[=!]~\s*(?P<kind>s|x|tr)?(?=/)")

#: classes that intentionally do not forward setLogger() to their REST client: class name -> reason
INTENDED_CLASSES = {
    "GenericApiCallProvider": "the client is the one of the caller and keeps its logger",
    "JotformFormWebhooks":
        "a helper of a trigger: the client is the one of the trigger, which gives it its logger",
    "ShipStationWebhooks":
        "a helper of a trigger: the client is the one of the trigger, which gives it its logger",
}

#: REST client members intentionally excluded from setLogger(): (file relative to qlib, class, member) -> reason
INTENDED_UNFORWARDED_MEMBERS = {
    ("GoogleDocumentAiDataProvider/GoogleDocumentAiDataProviderCommon.qc",
     "GoogleDocumentAiDataProviderCommon", "source_rest"):
        "retained only to keep the supplied client's shared connection manager open; requests go through rest",
}


def strip_code(src):
    """Returns source with comments, string literal contents, and regex literals blanked while preserving line numbers."""
    out = []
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
        elif c in "\"'":
            j = i + 1
            while j < n and src[j] != c:
                if src[j] == "\\":
                    j += 1
                j += 1
            out.append(c + c + "\n" * src.count("\n", i, min(j + 1, n)))
            i = j + 1
        else:
            m = REGEX_OP_RE.match(src, i)
            if m:
                out.append(src[i:m.end()] + "//")
                j = m.end()
                for _ in range(2 if m.group("kind") in ("s", "tr") else 1):
                    j += 1
                    while j < n and src[j] != "/" and src[j] != "\n":
                        if src[j] == "\\" and j + 1 < n and src[j + 1] != "\n":
                            j += 1
                        j += 1
                    if j >= n or src[j] == "\n":
                        break
                i = j + 1 if j < n and src[j] == "/" else j
                continue
            out.append(c)
            i += 1
    return "".join(out)


def closing(text, start):
    """Returns the index of the closing delimiter matching the one before start, or -1."""
    depth = 1
    i = start
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if not depth:
                return i
        i += 1
    return -1


def split_args(text):
    """Splits a top-level comma-separated argument list."""
    args = []
    depth = 0
    cur = []
    for c in text:
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if c == "," and not depth:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
    tail = "".join(cur).strip()
    if tail:
        args.append(tail)
    return args


def forwarded_targets(setter_body):
    """Returns (has_call, targets) from setLoggerAndGiveTo(logger, <targets>) call(s) in setter_body.

    Each identifier referenced in the 2nd argument (<targets>) is recorded; if it is a local snapshot variable
    initialized directly from a member before the call (e.g. ``*RestClientIo cur_api = api_rest;``), that member
    name is also added.  Identifiers mentioned elsewhere in setter_body outside <targets> are NOT included.
    """
    has_call = False
    targets = set()
    for m in GIVE_AND_SET_RE.finditer(setter_body):
        end = closing(setter_body, m.end())
        if end < 0:
            continue
        has_call = True
        args = split_args(setter_body[m.end():end])
        if len(args) < 2:
            continue
        # Local snapshot aliases declared before this call in the same setLogger() body
        prefix = setter_body[:m.start()]
        aliases = {}
        for am in LOCAL_SNAPSHOT_RE.finditer(prefix):
            aliases[am.group(1)] = am.group(2)
        target_expr = args[1]
        for ident in IDENT_RE.findall(target_expr):
            targets.add(ident)
            if ident in aliases:
                targets.add(aliases[ident])
    return has_call, targets


def parse_classes(sources):
    """Parses classes, REST client members, base classes, and setLogger() bodies from (rel, src) pairs."""
    classes = {}
    for rel, src in sources:
        t = strip_code(src)
        for m in CLASS_RE.finditer(t):
            i, d = m.end(), 1
            while d and i < len(t):
                d += (t[i] == "{") - (t[i] == "}")
                i += 1
            body = t[m.end():i]
            # Extract member declarations at depth 0 or 1 (inside public/private blocks), skipping method bodies.
            flat = []
            stack = []
            for k, c in enumerate(body):
                if c == "{":
                    stack.append(
                        re.search(
                            r"(?:public|private|private:internal|private:hierarchy)\s*$",
                            body[max(0, k - 24):k],
                        )
                        is not None
                    )
                flat.append(c if c == "\n" or all(stack) else " ")
                if c == "}" and stack:
                    stack.pop()
            flat = "".join(flat)
            members = [(x.group(1), t[:m.end() + x.start(1)].count("\n") + 1) for x in MEMBER_RE.finditer(flat)]

            sb = None
            for sm in SET_LOGGER_DEF_RE.finditer(body):
                # Must be at top level of the class body.
                if body.count("{", 0, sm.start()) != body.count("}", 0, sm.start()):
                    continue
                j, d = sm.end(), 1
                while d and j < len(body):
                    d += (body[j] == "{") - (body[j] == "}")
                    j += 1
                sb = body[sm.end():j]
                break

            bases = [
                b.strip().split("::")[-1]
                for b in re.sub(r"\b(public|private)\b", "", m.group(2) or "").split(",")
                if b.strip()
            ]
            name = m.group(1).split("::")[-1]
            # a final method that only returns a member gives the same object in every derived class
            getters = {g.group(1): g.group(2) for g in FINAL_GETTER_RE.finditer(body)}
            classes.setdefault(name, []).append({
                "name": name,
                "file": rel,
                "line": t[:m.start(1)].count("\n") + 1,
                "bases": bases,
                "members": members,
                "setter": sb,
                "getters": getters,
            })
    return classes


def _near(classes, c, name):
    candidates = classes.get(name, [])
    mod = c["file"].split("/")[0]
    return next((x for x in candidates if x["file"].split("/")[0] == mod), candidates[0] if candidates else None)


def _mro(classes, c, seen=()):
    yield c
    for b in c["bases"]:
        x = _near(classes, c, b)
        if x and x["name"] not in seen:
            yield from _mro(classes, x, seen + (c["name"],))


def check_sources(sources):
    """Returns (errors, checked_count, seen_intended_classes, seen_intended_members)."""
    classes = parse_classes(sources)
    all_classes = [c for clist in classes.values() for c in clist]
    errors = []
    checked = 0
    seen_intended_classes = set()
    seen_intended_members = set()

    for c in sorted(all_classes, key=lambda x: (x["file"], x["line"])):
        mod = c["file"].split("/")[0].removesuffix(".qm")
        if not mod.endswith(("Provider", "RestSchemaActions")):
            continue
        chain = list(_mro(classes, c))
        if "LoggerWrapper" not in [x["name"] for x in chain]:
            continue

        # Collect effective REST client members (direct and inherited), respecting INTENDED_UNFORWARDED_MEMBERS.
        effective_members = []
        seen_mnames = set()
        for anc in chain:
            for mname, _ in anc["members"]:
                key = (anc["file"], anc["name"], mname)
                if key in INTENDED_UNFORWARDED_MEMBERS:
                    seen_intended_members.add(key)
                    continue
                if mname not in seen_mnames:
                    seen_mnames.add(mname)
                    effective_members.append(mname)

        if not effective_members:
            continue
        # Only check classes that either declare a REST client member themselves or override setLogger().
        if not c["members"] and c["setter"] is None:
            continue
        if c["name"] in INTENDED_CLASSES:
            seen_intended_classes.add(c["name"])
            continue

        checked += 1
        setter = next((x for x in chain if x["setter"] is not None and x["name"] != "LoggerWrapper"), None)
        if setter is None:
            errors.append(
                f"{c['file']}:{c['line']}: {c['name']} holds REST client member(s) ({', '.join(effective_members)}) "
                f"but inherits no setLogger() override forwarding them with LoggerWrapper::setLoggerAndGiveTo()"
            )
            continue

        has_call, targets = forwarded_targets(setter["setter"])
        if not has_call:
            errors.append(
                f"{setter['file']}:{setter['line']}: {c['name']} reaches {setter['name']}::setLogger() which "
                f"does not use LoggerWrapper::setLoggerAndGiveTo()"
            )
            continue

        for anc in chain:
            targets |= {member for getter, member in anc["getters"].items() if getter in targets}
        missing = [m for m in effective_members if m not in targets]
        if missing:
            errors.append(
                f"{c['file']}:{c['line']}: {c['name']} reaches {setter['name']}::setLogger() whose "
                f"setLoggerAndGiveTo() target list omits REST client member(s): {', '.join(missing)}"
            )

    return errors, checked, seen_intended_classes, seen_intended_members


class ProviderLoggerForwardingTest(unittest.TestCase):
    def test_qlib_providers_forward_logger(self):
        sources = [
            (str(p.relative_to(QLIB)), p.read_text(errors="replace"))
            for p in sorted(QLIB.rglob("*.q[mc]"))
        ]
        errors, checked, seen_classes, seen_members = check_sources(sources)
        self.assertEqual([], errors, "\n" + "\n".join(errors))
        self.assertGreaterEqual(checked, 140)
        self.assertEqual(set(INTENDED_CLASSES), seen_classes)
        self.assertEqual(set(INTENDED_UNFORWARDED_MEMBERS), seen_members)

    def _base_sources(self):
        return [
            ("Logger.qm", "public class LoggerWrapper { setLogger(*LoggerInterface l) {} }\n"),
            ("DataProvider/AbstractDataProvider.qc",
             "public class AbstractDataProvider inherits LoggerWrapper {}\n"),
        ]

    def test_comment_start_in_string(self):
        """The text "/*" in a string starts no comment: the class after it is seen, as in the providers with a list of
        MIME types such as "image/*"."""
        for text in ('"image/*"', "'image/*'", '"a \\" /* b"', "x =~ /a\\/*b/"):
            sources = self._base_sources() + [
                ("FooDataProvider/Foo.qc", "const Types = %s;\n%s" % (text, """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
    }
}
const Others = "*/";
""")),
            ]
            errors, checked, _, _ = check_sources(sources)
            self.assertEqual(1, checked, text)
            self.assertEqual(1, len(errors), text)

    def test_detects_missing_set_logger(self):
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("FooDataProviderBase", errors[0])
        self.assertIn("rest", errors[0])

    def test_detects_missing_member(self):
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
        *RestClientIo::RestClientIo rest_v2;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("rest_v2", errors[0])

    def test_final_getter(self):
        """A final method that only returns the member stands for it; one that a derived class can replace does not."""
        for decl, count in (("final private", 0), ("private", 1)):
            sources = self._base_sources() + [
                ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private:internal {
        *RestClientIo::RestClientIo rest;
    }
    %s *RestClientIo::RestClientIo getOwnRestClient() {
        return rest;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
public class FooRequestDataProvider inherits FooDataProviderBase {
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (getOwnRestClient(),));
    }
}
""" % decl),
            ]
            errors, checked, _, _ = check_sources(sources)
            self.assertEqual(2, checked, decl)
            self.assertEqual(count, len(errors), decl)

    def test_detects_separate_set_logger_of(self):
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
    }
    setLogger(*LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
        Logger::LoggerWrapper::setLoggerOf(rest, logger, self);
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("setLoggerAndGiveTo", errors[0])

    def test_detects_omitted_inherited_member(self):
        """Planted fault: subclass overrides setLogger() forwarding only its own client and omits inherited rest."""
        sources = self._base_sources() + [
            ("RestSchemaActions/Base.qc", """
public class RestSchemaActionDataProvider inherits AbstractDataProvider {
    private {
        *AbstractRestClient rest;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
"""),
            ("FooDataProvider/Sub.qc", """
public class FooActionDataProvider inherits RestSchemaActionDataProvider {
    private {
        FooRestClientIo root_client;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (req_dp, root_client,));
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(2, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("FooActionDataProvider", errors[0])
        self.assertIn("rest", errors[0])

    def test_detects_member_mentioned_outside_target_list(self):
        """Planted fault: second client is mentioned in setLogger() body but omitted from setLoggerAndGiveTo() list."""
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
        *RestClientIo::RestClientIo rest_v2;
    }
    setLogger(*LoggerInterface logger) {
        *RestClientIo::RestClientIo unused = rest_v2;
        if (rest_v2) {
            log(LoggerLevel::DEBUG, "has v2");
        }
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("rest_v2", errors[0])

    def test_accepts_set_logger_and_give_to(self):
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
        *RestClientIo::RestClientIo rest_v2;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, rest_v2,));
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual([], errors)

    def test_accepts_snapshot_local_in_target_list(self):
        sources = self._base_sources() + [
            ("FooDataProvider/Foo.qc", """
public class FooDataProviderBase inherits AbstractDataProvider {
    private {
        RestClientIo::RestClientIo rest;
        *RestClientIo::RestClientIo rest_v2;
    }
    setLogger(*LoggerInterface logger) {
        *RestClientIo::RestClientIo cur_v2 = rest_v2;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, cur_v2,));
        if (*RestClientIo::RestClientIo after_v2 = rest_v2) {
            if (after_v2 !== cur_v2) {
                syncLazyClientLogger(after_v2);
            }
        }
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(1, checked)
        self.assertEqual([], errors)

    def test_accepts_inherited_set_logger(self):
        sources = self._base_sources() + [
            ("RestSchemaActions/Base.qc", """
public class RestSchemaActionDataProvider inherits AbstractDataProvider {
    private {
        *AbstractRestClient rest;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
"""),
            ("FooDataProvider/Sub.qc", """
public class FooActionDataProvider inherits RestSchemaActionDataProvider {
    private {
        FooRestClientIo root_client;
    }
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest, root_client,));
    }
}
"""),
        ]
        errors, checked, _, _ = check_sources(sources)
        self.assertEqual(2, checked)
        self.assertEqual([], errors)


if __name__ == "__main__":
    unittest.main()
