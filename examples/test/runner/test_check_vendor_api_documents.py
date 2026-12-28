#!/usr/bin/env python3
"""Exercise test/docker_test/check-vendor-api-documents.py, the nightly check of the vendors' API documents, and the
job vendor-api-documents of .gitlab-ci.yml that runs it (design/ci-vendor-api-documents.md).

No test uses the network: documents come from a server on the loopback address or from a stand-in for the fetch, and a
stand-in qore plays the importer.  examples/test/qlib/RestSchemaActions/VendorApiDocumentCheck.qtest runs the real one.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import contextlib
import hashlib
import http.server
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import resource
import signal
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "test/docker_test/check-vendor-api-documents.py"
CI = ROOT / ".gitlab-ci.yml"

spec = importlib.util.spec_from_file_location("check_vendor_api_documents", SCRIPT)
cva = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cva)

OLD = b'{"openapi": "3.0.3", "version": "old"}'
NEW = b'{"openapi": "3.0.3", "version": "new"}'
URL = "https://vendor.example/openapi.json"
BROKEN = 'create-item: name: option "name" is no longer declared'

REPORT_NONE = """demo: http://127.0.0.1:1/document.json
  written:  (dry run)

demo drift vs DemoDataProvider:DemoSchema::getActionSet():
no drift detected
"""
REPORT_COMPATIBLE = """
demo drift vs DemoDataProvider:DemoSchema::getActionSet():
1 difference(s) affecting 1 action(s):

list-items:
  [ok] limit: option "limit" is new
"""
REPORT_BREAKING = """
demo drift vs DemoDataProvider:DemoSchema::getActionSet():
3 difference(s) affecting 2 action(s):

list-items:
  [ok] limit: option "limit" is new

create-item:
  [BREAKING] name: option "name" is no longer declared
  [BREAKING] "POST /items" no longer resolves: path "/items" is not declared in the schema: path component "items" cannot be matched; expected one of: ["a", "b"]

2 breaking difference(s); the import is written but must not be committed until each has been reviewed
"""
EXCEPTION = """unhandled QORE User exception thrown in TID 1 at 2026-12-27 08:52:11.995894 Sun +01:00 (CET) in X::y() (/a/b.qc:1)
REST-SCHEMA-IMPORT-ERROR: {} (while importing the DemoDataProvider schema from "http://127.0.0.1:4/document.json")
call stack:
  1: X::y() (/a/b.qc:1)
"""


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Tree:
    """A source tree with one module that records one document"""

    def __init__(self, tmp, **config):
        self.root = Path(tmp)
        module = self.root / "qlib/DemoDataProvider"
        module.mkdir(parents=True)
        (self.root / cva.CONFIG).parent.mkdir(parents=True)
        self.record(URL, sha(OLD))
        self.config = {"hosts": ["vendor.example"], "reviewed": [], "documents": [
            {"module": "DemoDataProvider", "url": URL, "manifest": "DemoManifest::Manifest",
             "actions": "DemoSchema::getActionSet()"}]}
        self.config.update(config)
        self.write()

    def record(self, url, digest):
        (self.root / "qlib/DemoDataProvider/DemoSchema.qc").write_text(
            '"source_url": "{}",\n"source_sha256": "{}",\n'.format(url, digest))

    def write(self):
        (self.root / cva.CONFIG).write_text(json.dumps(self.config))

    def run(self, *args, data=NEW, drift=((), ()), error=None):
        """Runs the script with stand-ins for the fetch and the comparison; returns (exit code, stdout, stderr)"""
        def fetcher(url, hosts):
            self.fetched.append((url, hosts))
            if error:
                raise error
            return data

        def comparer(doc, content, root):
            self.compared.append(content)
            if isinstance(drift, Exception):
                raise drift
            return list(drift[0]), list(drift[1])

        self.fetched, self.compared = [], []
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cva.main(list(args), self.root, fetcher, comparer)
        return code, out.getvalue(), err.getvalue()


class ResultTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="qore-vendor-api-")
        self.addCleanup(tmp.cleanup)
        self.tree = Tree(tmp.name)

    def test_unchanged(self):
        code, out, _ = self.tree.run(data=OLD)
        self.assertEqual(0, code)
        self.assertRegex(out, r"(?m)^unchanged +DemoDataProvider " + re.escape(URL))
        self.assertEqual([(URL, ["vendor.example"])], self.tree.fetched)
        self.assertEqual([], self.tree.compared, "an unchanged document is not compared")

    def test_compatible_change(self):
        code, out, _ = self.tree.run(drift=(["list-items: limit: option \"limit\" is new"], ()))
        self.assertEqual(0, code)
        self.assertRegex(out, r"(?m)^compatible ")
        self.assertIn("1 compatible difference(s)", out)
        self.assertEqual([NEW], self.tree.compared)

    def test_breaking_change(self):
        code, out, _ = self.tree.run(drift=((), [BROKEN, BROKEN]))
        self.assertEqual(1, code)
        self.assertRegex(out, r"(?m)^breaking ")
        self.assertEqual(1, out.count("NEW BREAKING " + BROKEN), "each difference is reported once")

    def test_unreachable(self):
        code, out, _ = self.tree.run(error=cva.Unreachable("HTTP 503"))
        self.assertEqual(69, code)
        self.assertRegex(out, r"(?m)^not fetched .*\n    HTTP 503$")

    def test_gone(self):
        code, out, _ = self.tree.run(error=cva.Gone("HTTP 404"))
        self.assertEqual(1, code)
        self.assertRegex(out, r"(?m)^gone .*\n    no document at the address \(HTTP 404\)$")

    def test_comparison_failed_and_outdated(self):
        code, out, _ = self.tree.run(drift=ValueError("exit code 2: \x1b[31mbad"))
        self.assertEqual(1, code)
        self.assertRegex(out, r"(?m)^comparison failed .*\n    exit code 2:  \[31mbad$")
        code, out, _ = self.tree.run(drift=cva.Outdated("the installed module has another x.json"))
        self.assertEqual(69, code)
        self.assertRegex(out, r"(?m)^not compared ")

    def test_checksum_only(self):
        self.tree.config["documents"] = [{"module": "DemoDataProvider", "url": URL, "checksum_only": "a model"}]
        self.tree.write()
        code, out, _ = self.tree.run()
        self.assertEqual(0, code)
        self.assertRegex(out, r"(?m)^checksum only .*\n    a model$")
        self.assertEqual([], self.tree.compared)

    def test_a_failure_is_not_hidden_by_an_unreachable_document(self):
        results = [{"status": status} for status in (cva.UNCHANGED, cva.UNREACHABLE)]
        self.assertEqual(69, cva.exit_code(results))
        for status in (cva.BREAKING, cva.GONE, cva.FAILED):
            self.assertEqual(1, cva.exit_code(results + [{"status": status}]))
        for status in (cva.UNCHANGED, cva.COMPATIBLE, cva.KNOWN, cva.CHECKSUM_ONLY):
            self.assertEqual(0, cva.exit_code([{"status": status}]))

    def test_report_and_only(self):
        report = self.tree.root / "report.json"
        code, _, _ = self.tree.run("--report", str(report), "--only", "demo", drift=((), [BROKEN]))
        self.assertEqual(1, code)
        result = json.loads(report.read_text())[0]
        self.assertEqual((sha(OLD), sha(NEW), [BROKEN]), (result["recorded"], result["sha256"], result["breaking"]))
        with self.assertRaises(SystemExit) as raised:
            self.tree.run("--only", "nothing")
        self.assertEqual(2, raised.exception.code)


class ReviewTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="qore-vendor-api-")
        self.addCleanup(tmp.cleanup)
        self.tree = Tree(tmp.name)

    def reviews(self):
        return json.loads((self.tree.root / cva.CONFIG).read_text())["reviewed"]

    def test_accept_then_only_new_differences_fail(self):
        self.assertEqual(1, self.tree.run("--accept", " taken over in January ", "--owner", "part 1",
                                          drift=((), [BROKEN]))[0])
        review, = self.reviews()
        self.assertEqual({"module": "DemoDataProvider", "url": URL, "sha256": sha(NEW), "differences": [BROKEN],
                          "recorded": sha(OLD), "owner": "part 1", "reason": "taken over in January"},
                         {k: v for k, v in review.items() if k != "date"})
        self.assertTrue(cva.check_date(review["date"]))
        code, out, _ = self.tree.run(drift=((), [BROKEN]))
        self.assertEqual(0, code)
        self.assertRegex(out, r"(?m)^known ")
        # it holds in a later version of the document as well, but not for another difference
        code, out, _ = self.tree.run(data=NEW + b" ", drift=((), [BROKEN, "list-items: gone"]))
        self.assertEqual(1, code)
        self.assertIn("NEW BREAKING list-items: gone", out)
        self.assertNotIn("NEW BREAKING " + BROKEN, out)
        # a review whose difference is no longer there is mentioned
        code, out, _ = self.tree.run(drift=((), ()))
        self.assertEqual(0, code)
        self.assertIn("1 reviewed difference(s) are no longer there", out)
        self.assertIn("can be removed", out)

    def test_accept_an_address_that_is_gone(self):
        gone = cva.Gone("HTTP 410")
        self.assertEqual(1, self.tree.run("--accept", "retired version", "--owner", "part 1", error=gone)[0])
        self.assertIs(True, self.reviews()[0]["gone"])
        code, out, _ = self.tree.run(error=gone)
        self.assertEqual(0, code)
        self.assertIn("(HTTP 410): retired version", out)
        # it accepts no difference, and a reviewed difference does not accept that the address is gone
        self.assertEqual(1, self.tree.run("--accept", "later", "--owner", "part 1", drift=((), [BROKEN]))[0])
        self.tree.config["reviewed"] = self.reviews()[1:]
        self.tree.write()
        self.assertEqual(0, self.tree.run(drift=((), [BROKEN]))[0])
        self.assertEqual(1, self.tree.run(error=gone)[0])

    def test_accept_records_nothing_else(self):
        for kwargs in ({"data": OLD}, {"drift": (["x: y"], ())}, {"error": cva.Unreachable("HTTP 500")},
                       {"drift": ValueError("x")}):
            with self.subTest(**kwargs):
                self.tree.run("--accept", "reason", "--owner", "part 1", **kwargs)
                self.assertEqual([], self.reviews())
        for args in (["--accept", " ", "--owner", "x"], ["--accept", "x"], ["--accept", "x", "--owner", " "],
                     ["--owner", "x"]):
            with self.subTest(args=args), self.assertRaises(SystemExit):
                self.tree.run(*args)

    def test_a_review_ends_with_the_next_import(self):
        self.tree.run("--accept", "later", "--owner", "part 1", drift=((), [BROKEN]))
        self.assertEqual(0, self.tree.run(drift=((), [BROKEN]))[0])
        self.tree.record(URL, sha(b"imported"))
        code, out, _ = self.tree.run(drift=((), [BROKEN]))
        self.assertEqual(1, code)
        self.assertIn("NEW BREAKING " + BROKEN, out)
        self.assertIn("the module was imported again", out)
        # the same for an address that is gone
        self.tree.record(URL, sha(OLD))
        self.tree.config["reviewed"] = []
        self.tree.write()
        gone = cva.Gone("HTTP 404")
        self.tree.run("--accept", "later", "--owner", "part 1", error=gone)
        self.assertEqual(0, self.tree.run(error=gone)[0])
        self.tree.record(URL, sha(b"imported"))
        self.assertEqual(1, self.tree.run(error=gone)[0])

    def test_bad_reviews(self):
        good = {"module": "DemoDataProvider", "url": URL, "sha256": sha(NEW), "date": "2026-12-27", "reason": "r",
                "owner": "part 1", "recorded": sha(OLD),
                "differences": [BROKEN]}
        for change, message in (({"reason": " "}, "needs a reason"), ({"date": "27.12.2026"}, "needs a reason and a date"),
                                ({"date": None}, "needs a reason and a date"), ({"sha256": "12"}, "needs the SHA-256"),
                                ({"owner": ""}, "needs an owner"), ({"recorded": None}, "needs an owner and the SHA"),
                                ({"differences": []}, "and its differences"), ({"url": URL + "x"}, "no listed document"),
                                ({"gone": True}, "document that is gone")):
            with self.subTest(change=change):
                self.tree.config["reviewed"] = [dict(good, **change)]
                self.tree.write()
                code, _, err = self.tree.run()
                self.assertEqual(1, code)
                self.assertIn(message, err)
                self.assertEqual([], self.tree.fetched)


class ConfigTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="qore-vendor-api-")
        self.addCleanup(tmp.cleanup)
        self.tree = Tree(tmp.name)

    def error(self):
        self.tree.write()
        code, _, err = self.tree.run()
        self.assertEqual(1, code)
        self.assertEqual([], self.tree.fetched, "nothing is fetched with a wrong list")
        return err

    def test_the_list_matches_the_tree(self):
        recorded = cva.recorded_documents(ROOT)
        self.assertGreater(len(recorded), 30)
        config = cva.load_config(ROOT, recorded)
        self.assertEqual(len(recorded), len(config["documents"]))
        for doc in config["documents"]:
            with self.subTest(module=doc["module"], url=doc["url"]):
                if doc.get("spec"):
                    self.assertTrue((ROOT / "qlib" / doc["module"] / doc["spec"]).is_file())
        # every listed host is used
        self.assertEqual(sorted(config["hosts"]),
                         sorted({cva.urllib.parse.urlsplit(doc["url"]).hostname for doc in config["documents"]}))

    def test_a_document_that_is_not_listed(self):
        self.tree.config["documents"] = []
        self.assertIn("DemoDataProvider records {}, which is not listed".format(URL), self.error())

    def test_a_listed_document_that_is_not_recorded(self):
        self.tree.record("https://vendor.example/v2.json", sha(OLD))
        self.assertIn("is listed, but the module does not record it", self.error())

    def test_addresses(self):
        for url in ("http://vendor.example/a.json", "https://other.example/a.json", "file:///etc/passwd",
                    "https://vendor.example@other.example/a.json"):
            with self.subTest(url=url):
                self.tree.record(url, sha(OLD))
                self.tree.config["documents"][0]["url"] = url
                self.assertIn("must be https on one of the listed hosts", self.error())

    def test_incomplete_entries(self):
        doc = self.tree.config["documents"][0]
        for change in ({"actions": None}, {"manifest": None}, {"spec": "x.yaml"}):
            with self.subTest(change=change):
                self.tree.config["documents"] = [dict(doc, **change)]
                self.assertIn("either \"manifest\" or \"spec\" are needed", self.error())
        self.tree.config["documents"] = [dict(doc, checksum_only="x")]
        self.assertIn("\"checksum_only\" excludes", self.error())
        self.tree.config["documents"] = [doc, doc]
        self.assertIn("is listed twice", self.error())

    def test_not_json(self):
        (self.tree.root / cva.CONFIG).write_text("{")
        code, _, err = self.tree.run()
        self.assertEqual(1, code)
        self.assertIn("cannot be read", err)

    def test_pinned_addresses(self):
        commit = "0123456789abcdef0123456789abcdef01234567"
        base = "https://raw.githubusercontent.com/a/b/"
        self.assertEqual(base + "HEAD/c/d.yaml", cva.newest_url(base + commit + "/c/d.yaml"))
        for url in (base + "main/c/d.yaml", base + commit[1:] + "/c/d.yaml", "https://x.example/" + commit + "/d.yaml"):
            self.assertEqual(url, cva.newest_url(url))

    def test_two_checksums_of_one_address(self):
        with (self.tree.root / "qlib/DemoDataProvider/DemoSchema.qc").open("a") as output:
            output.write("\n" * 2000 + '"source_url": "{}",\n"source_sha256": "{}",\n'.format(URL, sha(NEW)))
        self.assertIn("records two checksums", self.error())


class Vendor(http.server.BaseHTTPRequestHandler):
    """The answers of a vendor's server, by path"""

    def do_GET(self):
        self.server.seen.append((self.path, dict(self.headers)))
        path = self.path
        if path.startswith("/to?"):
            self.send_response(302)
            self.send_header("Location", path[4:])
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path in ("/large-redirect", "/slow-redirect"):
            self.server.ended.clear()
            self.server.complete = False
            self.send_response(302)
            self.send_header("Location", "http://127.0.0.1:{}/a".format(self.server.server_address[1]))
            self.end_headers()
            try:
                if path == "/large-redirect":
                    for _ in range(64):
                        self.wfile.write(b"x" * (1 << 20))
                else:
                    # ends only when the client has gone, or after more time than the test allows
                    for _ in range(600):
                        if self.server.stop.wait(0.05):
                            break
                        self.wfile.write(b"x")
                self.server.complete = True
            except OSError:
                pass
            self.server.ended.set()
            self.close_connection = True
        elif path.startswith("/status/"):
            self.send_response(int(path[8:]))
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/short":
            self.send_response(200)
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"x" * 10)
            self.close_connection = True
        elif path == "/slow":
            # sends a byte now and then until the client has gone, with no total length
            self.send_response(200)
            self.end_headers()
            try:
                while not self.server.stop.wait(0.05):
                    self.wfile.write(b"x")
            except OSError:
                pass
        else:
            self.send_response(200)
            self.send_header("Content-Length", str(len(NEW)))
            self.end_headers()
            self.wfile.write(NEW)

    def log_message(self, *args):
        pass


class FetchTest(unittest.TestCase):
    def setUp(self):
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Vendor)
        self.server.seen = []
        self.server.stop = threading.Event()
        self.server.ended = threading.Event()
        thread = threading.Thread(target=self.server.serve_forever)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)
        self.addCleanup(self.server.stop.set)
        self.base = "http://127.0.0.1:{}".format(self.server.server_address[1])

    def refused(self, path, message, **kwargs):
        with self.assertRaises(cva.Unreachable) as raised:
            cva.fetch(self.base + path, ["127.0.0.1"], **kwargs)
        self.assertRegex(str(raised.exception), message)

    def test_document(self):
        secrets = {"GITHUB_ACCESS_TOKEN": "stand-in-secret", "http_proxy": "http://127.0.0.1:9", "no_proxy": ""}
        with mock.patch.dict(os.environ, secrets):
            self.assertEqual(NEW, cva.fetch(self.base + "/a", ["127.0.0.1"]))
        (path, headers), = self.server.seen
        self.assertEqual("/a", path)
        self.assertEqual("qore-api-document-check", headers["User-Agent"])
        self.assertNotIn("stand-in-secret", str(headers))
        self.assertFalse({"Authorization", "Cookie"} & set(headers))

    def test_limits(self):
        self.refused("/a", "larger than 10 bytes", max_size=10)
        self.assertEqual(NEW, cva.fetch(self.base + "/a", ["127.0.0.1"], max_size=len(NEW)))
        self.refused("/slow", "not complete after 0.3 s", timeout=0.3)
        self.refused("/short", "90 bytes early|IncompleteRead")

    def test_errors(self):
        for code in (404, 410):
            with self.assertRaises(cva.Gone):
                cva.fetch(self.base + "/status/{}".format(code), ["127.0.0.1"])
        for code in (401, 403, 429, 500, 503):
            self.refused("/status/{}".format(code), "HTTP {}".format(code))
        self.assertEqual(7, len(self.server.seen), "no request is repeated")

    def test_the_body_of_a_redirect_is_not_read(self):
        class Follow(cva.ListedHostsOnly):
            """follows a redirect of the plain test server as if it were to a listed https address"""

            def redirect_request(self, req, fp, code, msg, headers, newurl):
                secure = "https://127.0.0.1/a"
                followed = super().redirect_request(req, fp, code, msg, headers, secure)
                followed.full_url = newurl
                return followed

        with mock.patch.object(cva, "ListedHostsOnly", Follow):
            for path in ("/large-redirect", "/slow-redirect"):
                with self.subTest(path=path):
                    self.server.seen.clear()
                    self.assertEqual(NEW, cva.fetch(self.base + path, ["127.0.0.1"], max_size=1000, timeout=20))
                    self.assertEqual([path, "/a"], [seen[0] for seen in self.server.seen])
                    # the server could not send the whole body
                    self.assertTrue(self.server.ended.wait(60))
                    self.assertFalse(self.server.complete)

    def test_no_connection(self):
        with http.server.HTTPServer(("127.0.0.1", 0), Vendor) as closed:
            port = closed.server_address[1]
        with self.assertRaises(cva.Unreachable):
            cva.fetch("http://127.0.0.1:{}/a".format(port), ["127.0.0.1"])

    def test_redirects(self):
        # not https, another host, another scheme, another port: none is followed
        for target in (self.base + "/a", "https://other.example/a", "file:///etc/passwd", "ftp://127.0.0.1/a",
                       "https://127.0.0.1:{}/a".format(self.server.server_address[1])):
            with self.subTest(target=target):
                self.server.seen.clear()
                self.refused("/to?" + target, "not a listed host|HTTP 302")
                self.assertEqual(1, len(self.server.seen))

    def test_a_redirect_to_a_listed_host_is_followed(self):
        handler = cva.ListedHostsOnly(["vendor.example"])
        request = cva.urllib.request.Request(URL)
        followed = handler.redirect_request(request, io.BytesIO(), 302, "Found", {}, "https://vendor.example/new.json")
        self.assertEqual("https://vendor.example/new.json", followed.full_url)


# plays "qore": the answers for the import are files that the test numbers in the order of the calls
STAND_IN = """#!{python} -I
import json, os, sys, urllib.request
here = os.path.dirname(os.path.abspath(sys.argv[0]))
def log(entry):
    with open(here + "/calls", "a") as output:
        output.write(json.dumps(entry) + "\\n")
args = sys.argv[1:]
if args == ["--module-dir"]:
    print(here + "/modules")
elif "-ne" in args:
    log({{"eval": args[-1]}})
    print(open(here + ("/spec" if "parse_yaml" in args[-1] else "/operations")).read(), end="")
else:
    entry = json.load(open(args[args.index("--spec") + 1]))["documents"][0]
    count = sum("entry" in line for line in open(here + "/calls")) if os.path.exists(here + "/calls") else 0
    log({{"entry": entry, "args": args, "env": sorted(os.environ), "cwd": os.getcwd(),
         "document": urllib.request.urlopen(entry["source"]).read().decode()}})
    code, text = json.load(open(here + "/answers"))[count]
    print(text, end="")
    sys.exit(code)
"""


class CompareTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="qore-vendor-api-")
        self.addCleanup(tmp.cleanup)
        self.tree = Tree(Path(tmp.name) / "tree")
        self.bin = Path(tmp.name) / "bin"
        self.installed = self.bin / "modules/3.0.0/DemoDataProvider"
        self.installed.mkdir(parents=True)
        (self.bin / "qore").write_text(STAND_IN.format(python=sys.executable))
        (self.bin / "qore").chmod(0o755)
        self.doc = self.tree.config["documents"][0]

    def compare(self, *answers):
        (self.bin / "answers").write_text(json.dumps(answers))
        (self.bin / "calls").unlink(missing_ok=True)
        env = {"PATH": "{}:/usr/bin:/bin".format(self.bin), "GITHUB_ACCESS_TOKEN": "x", "CI_JOB_TOKEN": "x"}
        with mock.patch.dict(os.environ, env, clear=True):
            return cva.compare(self.doc, NEW, self.tree.root)

    def calls(self, kind="entry"):
        return [call for call in map(json.loads, (self.bin / "calls").read_text().splitlines()) if kind in call]

    def test_reports(self):
        self.assertEqual(([], []), self.compare((0, REPORT_NONE)))
        self.assertEqual((['list-items: limit: option "limit" is new'], []), self.compare((0, REPORT_COMPATIBLE)))
        compatible, breaking = self.compare((1, REPORT_BREAKING))
        self.assertEqual(1, len(compatible))
        # the other paths of the document are left out: they change without a change of the action
        self.assertEqual([BROKEN, 'create-item: "POST /items" no longer resolves: path "/items" is not declared in the '
                          'schema'], breaking)

    def test_the_importer_call(self):
        self.compare((0, REPORT_NONE))
        call, = self.calls()
        self.assertEqual([str(self.tree.root / cva.IMPORTER), "--dry-run", "--spec"], call["args"][:3])
        self.assertEqual(["--drift", "DemoDataProvider:DemoSchema::getActionSet()"], call["args"][4:])
        self.assertEqual("DemoDataProvider:DemoManifest::Manifest", call["entry"]["manifest"])
        # the document comes from a server, so the importer refuses references to files, and is the fetched one
        self.assertRegex(call["entry"]["source"], r"^http://127\.0\.0\.1:\d+/document\.json$")
        self.assertEqual(NEW.decode(), call["document"])
        # no variable of the job reaches the importer
        # the last ones are set by the shell, by Python and by macOS
        self.assertLessEqual(set(call["env"]), {"PATH", "HOME", "TMPDIR", "LANG", "TZ", "PWD", "SHLVL", "_", "LC_CTYPE",
                                                "__CF_USER_TEXT_ENCODING"})
        self.assertFalse(Path(call["cwd"]).exists(), "the temporary directory is removed")

    def test_the_entry_of_the_import_spec(self):
        self.doc = {"module": "DemoDataProvider", "url": URL, "spec": "demo-import.yaml",
                    "actions": ["A::one()", "A::two()"]}
        entry = {"source": URL, "output": "a.json", "manifest": "M:one", "provenance": "S.qc", "const": "P",
                 "normalize": [{"reason": "r"}]}
        (self.bin / "spec").write_text(json.dumps({"documents": [
            entry, {"source": "https://vendor.example/x", "output": "x"},
            dict(entry, manifest="M:two", source="vendored.yaml", source_url=URL, ops="ops.txt")]}))
        self.assertEqual(3, len(self.compare((0, REPORT_COMPATIBLE), (1, REPORT_BREAKING))[0] + [0]))
        first, second = self.calls()
        self.assertEqual(("M:one", [{"reason": "r"}]), (first["entry"]["manifest"], first["entry"]["normalize"]))
        self.assertEqual("DemoDataProvider:A::one()", first["args"][-1])
        self.assertEqual("DemoDataProvider:A::two()", second["args"][-1])
        self.assertEqual(str(self.tree.root / "qlib/DemoDataProvider/ops.txt"), second["entry"]["ops"])
        for call in (first, second):
            # nothing of the tree is written
            self.assertFalse({"provenance", "const", "source_url"} & set(call["entry"]))
            self.assertTrue(os.path.isabs(call["entry"]["output"]))
            self.assertNotIn(str(self.tree.root), call["entry"]["output"])
        self.doc["actions"] = "A::one()"
        with self.assertRaisesRegex(ValueError, "2 entries for the address"):
            self.compare((0, REPORT_NONE))

    def test_missing_operations_do_not_hide_other_differences(self):
        (self.bin / "operations").write_text('["GET /items", "POST /items", "GET /old"]')
        missing = EXCEPTION.format('operation "{}" was selected, but the document declares {}')
        result = self.compare((3, missing.format("GET /old", "no such path")),
                              (3, missing.format("POST /items", 'only ["get"] for "/items"')), (1, REPORT_BREAKING))
        self.assertEqual(2, len(result[1]))
        calls = self.calls()
        self.assertEqual(3, len(calls))
        self.assertEqual(["GET /items"], calls[2]["entry"]["op"])
        self.assertNotIn("manifest", calls[2]["entry"])
        self.assertEqual(1, len(self.calls("eval")))

    def test_every_operation_is_missing(self):
        (self.bin / "operations").write_text('["GET /old"]')
        answer = EXCEPTION.format('operation "GET /old" was selected, but the document declares no such path, with or '
                                  'without normalizing trailing slashes; 3 path(s) are declared')
        self.assertEqual(([], ['(import): REST-SCHEMA-IMPORT-ERROR: operation "GET /old" was selected, but the document '
                               'declares no such path']), self.compare((3, answer), (3, answer)))

    def test_a_document_that_the_importer_refuses(self):
        self.assertEqual(([], ["(import): REST-SCHEMA-IMPORT-ERROR: the external reference \"/etc/passwd\" is refused"]),
                         self.compare((3, EXCEPTION.format('the external reference "/etc/passwd" is refused'))))

    def test_the_text_of_a_refusal_is_the_same_in_every_run(self):
        # a reviewed difference is known by its text, also when it is shortened
        text = 'the document for "/tmp/vendor-api-{}/output" does not load: ' + "x" * 1000
        answers = [EXCEPTION.replace(":4/", ":{}/".format(port)).format(text.format(name))
                   for port, name in ((40001, "aaaa"), (51234, "bbbb"))]
        first, second = (self.compare((3, answer))[1] for answer in answers)
        self.assertEqual(first, second)
        self.assertRegex(first[0], r"for the output does not load: x+\.\.\. \[[0-9a-f]{16}\]$")
        self.assertNotEqual(first, self.compare((3, answers[0].replace("xx (", "xy (")))[1])

    def test_failures_are_not_differences(self):
        for code, text in ((2, "parse error\n"), (3, "no exception\n"), (2, EXCEPTION), (139, ""), (0, "no report\n"),
                           (1, REPORT_NONE), (0, REPORT_BREAKING), (1, REPORT_BREAKING.replace("3 diff", "4 diff"))):
            with self.subTest(code=code, text=text[:20]):
                with self.assertRaisesRegex(ValueError, "exit code {}".format(code)):
                    self.compare((code, text))

    def test_paths_that_need_another_spelling(self):
        text = REPORT_NONE + "\n2 operation(s) resolved only after normalizing the path; the manifest has to name it\n"
        self.assertEqual(["(paths): 2 operation(s) resolve only with another spelling of the path"],
                         self.compare((1, text))[1])

    def test_installed_module(self):
        (self.tree.root / "qlib/DemoDataProvider/demo-openapi.json").write_text("{}")
        with self.assertRaisesRegex(cva.Outdated, "another demo-openapi.json"):
            self.compare((0, REPORT_NONE))
        (self.installed / "demo-openapi.json").write_text("{ }")
        with self.assertRaisesRegex(cva.Outdated, "another demo-openapi.json"):
            self.compare((0, REPORT_NONE))
        (self.installed / "demo-openapi.json").write_text("{}")
        self.assertEqual(([], []), self.compare((0, REPORT_NONE)))
        self.installed.rename(self.installed.parent / "Other")
        with self.assertRaisesRegex(cva.Outdated, "is not installed"):
            self.compare((0, REPORT_NONE))

    def test_time_limit_ends_every_process(self):
        with tempfile.TemporaryDirectory(prefix="qore-vendor-api-") as tmp:
            fifo = Path(tmp) / "fifo"
            os.mkfifo(fifo)
            # the child of the command holds the FIFO open for writing: its end is seen as the end of the file
            reader = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
            try:
                code, _ = cva.run(["sh", "-c", 'sleep 600 > "$1" & echo x > "$1"; wait', "sh", str(fifo)],
                                  {"PATH": "/usr/bin:/bin"}, tmp, 1)
                self.assertIsNone(code)
                os.set_blocking(reader, True)
                self.assertEqual(b"x\n", os.read(reader, 100))
                self.assertEqual(b"", os.read(reader, 100))
            finally:
                os.close(reader)

    def test_output_limit(self):
        with tempfile.TemporaryDirectory(prefix="qore-vendor-api-") as tmp:
            code, text = cva.run(["yes"], {"PATH": "/usr/bin:/bin"}, tmp, 60, 1 << 20)
            self.assertNotIn(code, (0, None), "the command ends with the limit, not with the time")
            self.assertEqual(1 << 20, len(text))
            # the limits are the command's only, and it has the default signal actions
            code, text = cva.run(["sh", "-c", "ulimit -Hf; ulimit -Hc; kill -PIPE $$; echo ignored"],
                                 {"PATH": "/usr/bin:/bin"}, tmp, 60, 1 << 20)
            self.assertEqual((-signal.SIGPIPE, "0"), (code, text.split()[-1]))
            self.assertNotEqual(1 << 20, resource.getrlimit(resource.RLIMIT_FSIZE)[0])

    def test_text_for_the_log(self):
        self.assertEqual("a  b", cva.clean("a\r\nb"))
        self.assertNotIn("\x1b", cva.clean("\x1b[0Ksection_start:1:x\r\x1b[0K"))
        self.assertEqual("x" * 10, cva.clean("x" * 10, 10))
        self.assertRegex(cva.clean("x" * 11, 10), r"^x{10}\.\.\. \[[0-9a-f]{16}\]$")
        # long texts that differ only at their end stay different
        self.assertNotEqual(cva.clean("x" * 11, 10), cva.clean("x" * 10 + "y", 10))


class JobTest(unittest.TestCase):
    def test_job(self):
        text = CI.read_text()
        job = re.search(r"(?m)^vendor-api-documents:\n((?:[ \n].*\n|\n)+)", text).group(1)
        self.assertIn("    - python3 -I test/docker_test/check-vendor-api-documents.py --report vendor-api-report.json\n",
                      job)
        self.assertRegex(job, r"(?m)^  allow_failure:\n    exit_codes: \[69\]$")
        self.assertRegex(job, r"(?m)^  timeout: 30 minutes$")
        # a vendor's outage is not retried
        self.assertRegex(job, r"(?m)^  retry:\n    max: 1\n    when: \[runner_system_failure\]$")
        self.assertRegex(job, r"(?m)^  tags:\n    - k8s\n    - amd64$")
        self.assertRegex(job, r"(?m)^  services: \[\]$")

    def test_pipeline_name(self):
        workflow = re.search(r"(?m)^workflow:\n((?: .*\n)+)", CI.read_text()).group(1)
        self.assertTrue(workflow.startswith("  name: $QORE_CI_PIPELINE_NAME\n"))
        self.assertIn('''    - if: $QORE_CI_NIGHTLY == "vendor-api"
      variables:
        QORE_CI_PIPELINE_NAME: "vendor API documents"
''', workflow)


if __name__ == "__main__":
    unittest.main()
