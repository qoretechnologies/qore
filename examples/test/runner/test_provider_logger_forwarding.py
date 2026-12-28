#!/usr/bin/env python3
"""Every data provider class in qlib that holds a REST client gives it its logger with
LoggerWrapper::setLoggerAndGiveTo() (qore#10282).

A class of a data provider module (or RestSchemaActions) that inherits LoggerWrapper (directly or through
AbstractDataProvider) and holds one or more REST client members must inherit a setLogger() method (not
LoggerWrapper::setLogger() itself) that:
- calls LoggerWrapper::setLoggerAndGiveTo() (all-or-nothing, rather than separate setLoggerOf() calls); and
- names every REST client member of the class (except members listed in INTENDED_UNFORWARDED_MEMBERS).

Classes listed in INTENDED_CLASSES intentionally leave their client's logger unchanged (for example,
GenericApiCallProvider wraps a caller-owned client).  Modules listed in KNOWN_PENDING_10242 are tracked
separately by qore#10242 and are skipped here until that change lands.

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
REGEX_OP_RE = re.compile(r"[=!]~\s*(?P<kind>s|x|tr)?(?=/)")

#: classes that intentionally do not forward setLogger() to their REST client: class name -> reason
INTENDED_CLASSES = {
    "GenericApiCallProvider": "the client is the one of the caller and keeps its logger",
}

#: REST client members intentionally excluded from setLogger(): (file relative to qlib, class, member) -> reason
INTENDED_UNFORWARDED_MEMBERS = {
    ("GoogleDocumentAiDataProvider/GoogleDocumentAiDataProviderCommon.qc",
     "GoogleDocumentAiDataProviderCommon", "source_rest"):
        "retained only to keep the supplied client's shared connection manager open; requests go through rest",
}

#: modules tracked separately by qore#10242 (skipped until that issue lands)
KNOWN_PENDING_10242 = frozenset({
    "AftershipDataProvider",
    "AnthropicDataProvider",
    "AwsS3DataProvider",
    "AzureOpenAiDataProvider",
    "DropboxDataProvider",
    "EasyPostDataProvider",
    "FirecrawlDataProvider",
    "GoogleCloudStorageDataProvider",
    "GoogleDataProvider",
    "GoogleDriveDataProvider",
    "GrokDataProvider",
    "HuggingFaceDataProvider",
    "LinkedInDataProvider",
    "LinkedInOrganizationsDataProvider",
    "OneDriveDataProvider",
    "OpenAiDataProvider",
    "SendCloudDataProvider",
    "TallyDataProvider",
    "UnbounceDataProvider",
    "VertexAiDataProvider",
})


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
            classes.setdefault(name, []).append({
                "name": name,
                "file": rel,
                "line": t[:m.start(1)].count("\n") + 1,
                "bases": bases,
                "members": members,
                "setter": sb,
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


def check_sources(sources, pending_modules=KNOWN_PENDING_10242):
    """Returns (errors, checked_count, seen_intended_classes, seen_intended_members)."""
    classes = parse_classes(sources)
    all_classes = [c for clist in classes.values() for c in clist]
    errors = []
    checked = 0
    seen_intended_classes = set()
    seen_intended_members = set()

    for c in sorted(all_classes, key=lambda x: (x["file"], x["line"])):
        mod = c["file"].split("/")[0].removesuffix(".qm")
        if not c["members"] or not mod.endswith(("Provider", "RestSchemaActions")):
            continue
        chain = list(_mro(classes, c))
        if "LoggerWrapper" not in [x["name"] for x in chain]:
            continue
        if c["name"] in INTENDED_CLASSES:
            seen_intended_classes.add(c["name"])
            continue
        if mod in pending_modules:
            continue

        checked += 1
        setter = next((x for x in chain if x["setter"] is not None and x["name"] != "LoggerWrapper"), None)
        if setter is None:
            mnames = ", ".join(n for n, _ in c["members"])
            errors.append(
                f"{c['file']}:{c['line']}: {c['name']} holds REST client member(s) ({mnames}) but inherits "
                f"no setLogger() override forwarding them with LoggerWrapper::setLoggerAndGiveTo()"
            )
            continue

        sb = setter["setter"]
        if "setLoggerAndGiveTo" not in sb:
            errors.append(
                f"{setter['file']}:{setter['line']}: {c['name']} reaches {setter['name']}::setLogger() which "
                f"does not use LoggerWrapper::setLoggerAndGiveTo()"
            )

        required_members = []
        for mname, _ in c["members"]:
            key = (c["file"], c["name"], mname)
            if key in INTENDED_UNFORWARDED_MEMBERS:
                seen_intended_members.add(key)
            else:
                required_members.append(mname)
        missing = [m for m in required_members if not re.search(r"\b%s\b" % re.escape(m), sb)]
        if missing:
            errors.append(
                f"{c['file']}:{c['line']}: {c['name']} reaches {setter['name']}::setLogger() which does not "
                f"forward to REST client member(s): {', '.join(missing)}"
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
        self.assertGreaterEqual(checked, 110)
        self.assertEqual(set(INTENDED_CLASSES), seen_classes)
        self.assertEqual(set(INTENDED_UNFORWARDED_MEMBERS), seen_members)

    def _base_sources(self):
        return [
            ("Logger.qm", "public class LoggerWrapper { setLogger(*LoggerInterface l) {} }\n"),
            ("DataProvider/AbstractDataProvider.qc",
             "public class AbstractDataProvider inherits LoggerWrapper {}\n"),
        ]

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
        errors, checked, _, _ = check_sources(sources, pending_modules=frozenset())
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
        errors, checked, _, _ = check_sources(sources, pending_modules=frozenset())
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("rest_v2", errors[0])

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
        errors, checked, _, _ = check_sources(sources, pending_modules=frozenset())
        self.assertEqual(1, checked)
        self.assertEqual(1, len(errors))
        self.assertIn("setLoggerAndGiveTo", errors[0])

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
        errors, checked, _, _ = check_sources(sources, pending_modules=frozenset())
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
        errors, checked, _, _ = check_sources(sources, pending_modules=frozenset())
        self.assertEqual(2, checked)
        self.assertEqual([], errors)


if __name__ == "__main__":
    unittest.main()
