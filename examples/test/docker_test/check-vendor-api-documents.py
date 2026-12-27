#!/usr/bin/env python3
"""Compares the API documents that the data provider modules were imported from with the vendors' newest ones.

Copyright (C) 2026 Qore Technologies, s.r.o.

A module that generates its actions from a vendor's API document records the document's address and SHA-256
("source_url" and "source_sha256" in qlib).  For each of them this script fetches the newest document; when its checksum
differs from the recorded one, tools/rest-schema-import.qr imports it without writing anything and reports what the
new document changes for the module's actions.  See design/ci-vendor-api-documents.md.

The importer and the modules that it loads are run by the Qore in the PATH with its installed modules, so that no build
is needed: the CI image's library is often older than the tree, and the tree's modules may not load in it.  A module of
the image that was imported from another document than the tree's is reported and not compared.

    check-vendor-api-documents.py [--only TEXT] [--report FILE] [--accept REASON --owner OWNER]

Exit codes:
    0   no document has a new breaking difference
    1   a new breaking difference, a document that is gone, a comparison that could not be made, or an error in the list
        of documents
    2   wrong usage
    69  (EX_UNAVAILABLE) nothing of the above, but a document could not be fetched, or the installed module is not yet the
        one of the tree

The documents are data from outside: they are fetched with https only, from the hosts in the list only (also after a
redirect), up to a size and a time limit, and no credentials are sent.  The importer gets a document from a server on
the loopback address, not as a local file: it then refuses a document that refers to other files.  It runs without the
CI job's variables.
"""

import argparse
import concurrent.futures
import datetime
import hashlib
import http.client
import http.server
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

EX_UNAVAILABLE = 69
ROOT = Path(__file__).resolve().parents[3]
CONFIG = "examples/test/docker_test/vendor-api-documents.json"
IMPORTER = "tools/rest-schema-import.qr"
USER_AGENT = "qore-api-document-check"
MAX_SIZE = 64 * 1024 * 1024
FETCH_TIMEOUT = 120
COMPARE_TIMEOUT = 600
MAX_OUTPUT = 64 * 1024 * 1024
PINNED = re.compile(r"https://raw\.githubusercontent\.com/([^/]+/[^/]+)/[0-9a-f]{40}/(.+)")
# the exit code of qore after an unhandled exception
QORE_EXCEPTION = 3
SHA256 = re.compile(r"[0-9a-f]{64}")

UNCHANGED = "unchanged"
COMPATIBLE = "compatible"
KNOWN = "known"
CHECKSUM_ONLY = "checksum only"
BREAKING = "breaking"
GONE = "gone"
FAILED = "comparison failed"
UNREACHABLE = "not fetched"
OUTDATED = "not compared"
FAILURES = (BREAKING, GONE, FAILED)
UNAVAILABLE = (UNREACHABLE, OUTDATED)


class ConfigError(Exception):
    """The list of documents is wrong or does not match the modules"""


class Gone(Exception):
    """The vendor's server answers that there is no document at the address"""


class Unreachable(Exception):
    """The document could not be fetched"""


class Outdated(Exception):
    """The installed module is not the one of the tree"""


def clean(text, limit=600):
    """Text from a document for the log: no control characters, no unlimited lines"""
    text = "".join(char if char.isprintable() else " " for char in str(text)).strip()
    if len(text) <= limit:
        return text
    # the checksum tells two long texts apart that begin in the same way: a reviewed difference is known by its text
    return "{}... [{}]".format(text[:limit], hashlib.sha256(text.encode("utf-8", "replace")).hexdigest()[:16])


def newest_url(url):
    """The address of the newest document: a GitHub address that names a commit is followed on the default branch"""
    match = PINNED.fullmatch(url)
    return "https://raw.githubusercontent.com/{}/HEAD/{}".format(*match.groups()) if match else url


def recorded_documents(root):
    """The documents that the modules record: {(module, newest address): recorded SHA-256}"""
    result = {}
    qlib = Path(root) / "qlib"
    for path in sorted(p for p in qlib.rglob("*") if p.suffix in (".qc", ".qm", ".json") and p.is_file()):
        text = path.read_text(encoding="utf-8", errors="replace")
        if "source_sha256" not in text:
            continue
        urls = list(re.finditer(r'"source_url":\s*"([^"]+)"', text))
        for sha in re.finditer(r'"source_sha256":\s*"([0-9a-f]{64})"', text):
            near = [url for url in urls if abs(url.start() - sha.start()) < 1500]
            if not near:
                # a record without an address has nothing to fetch
                continue
            url = min(near, key=lambda item: abs(item.start() - sha.start()))
            key = (path.relative_to(qlib).parts[0].split(".")[0], newest_url(url.group(1)))
            if result.setdefault(key, sha.group(1)) != sha.group(1):
                raise ConfigError("{} records two checksums of {}".format(*key))
    return result


def check_date(value):
    try:
        return datetime.date.fromisoformat(value).isoformat() == value
    except (TypeError, ValueError):
        return False


def load_config(root, recorded):
    """Reads the list of documents and checks it against the documents that the modules record"""
    path = Path(root) / CONFIG
    try:
        config = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as err:
        raise ConfigError("{} cannot be read: {}".format(CONFIG, err)) from err
    errors = []
    listed = {}
    hosts = config.get("hosts") or []
    for doc in config.get("documents") or []:
        key = (doc.get("module"), doc.get("url"))
        name = "{} {}".format(*key)
        if key in listed:
            errors.append(name + " is listed twice")
        listed[key] = doc
        url = urllib.parse.urlsplit(doc.get("url") or "")
        if url.scheme != "https" or url.hostname not in hosts:
            errors.append(name + ": the address must be https on one of the listed hosts")
        if doc.get("checksum_only"):
            if set(doc) != {"module", "url", "checksum_only"}:
                errors.append(name + ": \"checksum_only\" excludes \"manifest\", \"actions\" and \"spec\"")
        elif not doc.get("actions") or bool(doc.get("manifest")) == bool(doc.get("spec")):
            errors.append(name + ": \"actions\" and either \"manifest\" or \"spec\" are needed")
    for key in sorted(set(recorded) - set(listed)):
        errors.append("{} records {}, which is not listed".format(*key))
    for key in sorted(set(listed) - set(recorded), key=str):
        errors.append("{} {} is listed, but the module does not record it".format(*key))
    for review in config.get("reviewed") or []:
        name = "the review of {} {}".format(review.get("module"), review.get("url"))
        if (review.get("module"), review.get("url")) not in listed:
            errors.append(name + " is of no listed document")
        if not str(review.get("reason") or "").strip() or not check_date(review.get("date")):
            errors.append(name + " needs a reason and a date (YYYY-MM-DD)")
        if not str(review.get("owner") or "").strip() or not SHA256.fullmatch(str(review.get("recorded"))):
            errors.append(name + " needs an owner and the SHA-256 that the module recorded")
        if review.get("gone") is True:
            if review.get("differences") or review.get("sha256"):
                errors.append(name + " is of a document that is gone: it has no checksum and no differences")
        elif not SHA256.fullmatch(str(review.get("sha256"))) or not review.get("differences"):
            errors.append(name + " needs the SHA-256 of the reviewed document and its differences")
    if errors:
        raise ConfigError("{}:\n  {}".format(CONFIG, "\n  ".join(errors)))
    return config


class ListedHostsOnly(urllib.request.HTTPRedirectHandler):
    """Follows a redirect only with https and to a listed host"""

    def __init__(self, hosts):
        self.hosts = hosts

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        url = urllib.parse.urlsplit(newurl)
        if url.scheme != "https" or url.hostname not in self.hosts or url.port not in (None, 443):
            raise Unreachable("redirected to {}://{}, which is not a listed host".format(
                clean(url.scheme, 20), clean(url.hostname, 100)))
        # urllib reads the body of the redirect without a limit of its size or time; a closed one reads as empty
        fp.close()
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url, hosts, max_size=MAX_SIZE, timeout=FETCH_TIMEOUT, handlers=()):
    """Fetches a document once: the next night is the next attempt"""
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), ListedHostsOnly(hosts), *handlers)
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    end = time.monotonic() + timeout
    try:
        with opener.open(request, timeout=min(30, timeout)) as response:
            data = bytearray()
            while True:
                chunk = response.read1(1 << 16)
                if not chunk:
                    break
                data += chunk
                if len(data) > max_size:
                    raise Unreachable("larger than {} bytes".format(max_size))
                if time.monotonic() > end:
                    raise Unreachable("not complete after {} s".format(timeout))
            if response.length:
                raise Unreachable("the connection ended {} bytes early".format(response.length))
    except urllib.error.HTTPError as err:
        with err:
            if err.code in (404, 410):
                raise Gone("HTTP {}".format(err.code)) from None
            raise Unreachable("HTTP {}".format(err.code)) from None
    except (OSError, ValueError, http.client.HTTPException) as err:
        raise Unreachable(clean(getattr(err, "reason", None) or err or type(err).__name__, 200)) from None
    if not data:
        raise Unreachable("empty answer")
    return bytes(data)


class LoopbackDocument:
    """Serves one document on the loopback address, for the importer"""

    def __init__(self, data, suffix):
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = "http://127.0.0.1:{}/document{}".format(self.server.server_address[1], suffix)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self.url

    def __exit__(self, *args):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()


def child_env(home):
    """The environment of the importer: nothing of the job's variables but the search paths"""
    env = {name: os.environ[name] for name in ("PATH", "LD_LIBRARY_PATH", "LANG", "TZ") if name in os.environ}
    env.update(HOME=home, TMPDIR=home)
    return env


def check_installed(module, root, env):
    """Checks that the installed module has the files of the tree's: its document and the import spec"""
    code, text = run(["qore", "--module-dir"], env, env["HOME"], 60)
    if code != 0:
        raise ValueError("qore --module-dir failed: {}".format(last_error(text)))
    base = Path(text.strip())
    installed = [path for path in [base / module, *sorted(base.glob("*/" + module))] if path.is_dir()]
    if not installed:
        raise Outdated("{} is not installed in {}".format(module, base))
    for path in sorted((Path(root) / "qlib" / module).iterdir()):
        if path.is_file() and path.suffix in (".json", ".yaml", ".yml"):
            other = installed[-1] / path.name
            if not other.is_file() or other.read_bytes() != path.read_bytes():
                raise Outdated("the installed module has another {} than the tree; a newer CI image will have it"
                               .format(path.name))


# sets the limits in the child only and then becomes the command: macOS has no prlimit program, and a preexec_fn is not
# safe with threads.  Python ignores the two signals, and the command would inherit that
LIMITED = """import os, resource, signal, sys
for name in ("SIGPIPE", "SIGXFSZ"):
    signal.signal(getattr(signal, name), signal.SIG_DFL)
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
resource.setrlimit(resource.RLIMIT_FSIZE, (int(sys.argv[1]),) * 2)
os.execvp(sys.argv[2], sys.argv[2:])
"""


def run(command, env, cwd, timeout, max_output=MAX_OUTPUT):
    """Runs a command in a process group of its own, which is ended with it; returns its exit code and output.  A file
    that it writes, its output included, cannot get larger than max_output"""
    command = [sys.executable, "-I", "-c", LIMITED, str(max_output)] + command
    with tempfile.TemporaryFile() as output:
        with subprocess.Popen(command, env=env, cwd=cwd, stdin=subprocess.DEVNULL, stdout=output,
                              stderr=subprocess.STDOUT, start_new_session=True) as process:
            try:
                code = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                code = None
            finally:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
        output.seek(0)
        return code, output.read(16 * 1024 * 1024).decode("utf-8", "replace")


def import_entries(doc, root, source, env, tmp):
    """The entries of the import spec for the comparisons of a document: those of the module for the address, with
    another source and output"""
    if not doc.get("spec"):
        entries = [{"manifest": "{}:{}".format(doc["module"], doc["manifest"])}]
    else:
        path = Path(root) / "qlib" / doc["module"] / doc["spec"]
        code, text = run(["qore", "-l", "json", "-l", "yaml", "-ne",
                          "printf('%s', make_json(parse_yaml(File::readTextFile(ENV.QORE_CHECK_SPEC))));"],
                         dict(env, QORE_CHECK_SPEC=str(path)), tmp, COMPARE_TIMEOUT)
        if code != 0:
            raise ValueError("{} cannot be read: {}".format(doc["spec"], last_error(text)))
        entries = [item for item in json.loads(text)["documents"]
                   if newest_url(item.get("source_url") or item["source"]) == doc["url"]]
    if len(entries) != len(action_sets(doc)):
        raise ValueError("{} has {} entries for the address, but \"actions\" names {} action set(s)".format(
            doc.get("spec"), len(entries), len(action_sets(doc))))
    for entry in entries:
        if entry.get("ops") and not os.path.isabs(entry["ops"]):
            entry["ops"] = str(path.parent / entry["ops"])
        for name in ("provenance", "const", "source_url"):
            entry.pop(name, None)
        entry.update(name=doc["module"], source=source, output=str(Path(tmp) / "output"))
    return entries


def action_sets(doc):
    """The expressions of the module's action sets for the document: more than one when the module imports parts of the
    document separately, in the order of its import spec"""
    return doc["actions"] if isinstance(doc["actions"], list) else [doc["actions"]]


def manifest_operations(manifest, env, tmp):
    """The operations of a manifest ("MODULE:EXPRESSION"), as "METHOD /path" """
    module, expression = manifest.split(":", 1)
    code, text = run(["qore", "-l", "json", "-l", module, "-ne",
                      "printf('%s', make_json((map $1.method.upr() + ' ' + $1.path, " + expression + ")));"], env, tmp,
                     COMPARE_TIMEOUT)
    if code != 0:
        raise ValueError("the manifest {} cannot be read: {}".format(manifest, last_error(text)))
    return list(dict.fromkeys(json.loads(text)))


def importer_error(text):
    """The exception that ended the importer, without what differs from run to run; None when there is none"""
    match = re.search(r"(?ms)^unhandled QORE \S+ exception .*?^([A-Z][A-Z0-9-]+: .*?)(?=^call stack:|\Z)", text)
    if not match:
        return None
    # the port of the loopback server and the temporary directory are removed before a long text gets its checksum
    error = re.sub(r"\s+", " ", match.group(1))
    error = re.sub(r"(, with or without normalizing| \(while importing the \S+ schema from ).*", "", error)
    return clean(re.sub(r'"[^"]*/vendor-api-[^"]*"', "the output", error))


def last_error(text):
    """The error in the output of a failed run: the text of the exception, or else the last line"""
    lines = [line for line in (clean(line, 500) for line in text.splitlines()) if line]
    return importer_error(text) or (lines[-1] if lines else "no output")


def parse_drift(text):
    """The differences in the importer's report: (compatible, breaking), each a list of "action: difference"; None when
    the text has no complete report"""
    match = re.search(r"(?m)^.* drift vs .*:\n(no drift detected|(\d+) difference\(s\) affecting \d+ action\(s\):)$",
                      text)
    if not match:
        return None
    compatible, breaking = [], []
    action = None
    for line in text[match.end():].splitlines():
        found = re.match(r"  \[(ok|BREAKING)\] (.*)$", line)
        if found and action:
            (breaking if found.group(1) == "BREAKING" else compatible).append(
                # the document's other paths and operations say nothing about the action and change often
                clean("{}: {}".format(action, re.sub(r"(: path component |; declared operations: ).*", "",
                                                      found.group(2)))))
        elif re.fullmatch(r"\S+:", line):
            action = line[:-1]
    if len(compatible) + len(breaking) != int(match.group(2) or 0):
        return None
    unresolved = re.search(r"(?m)^(\d+) operation\(s\) resolved only after normalizing the path", text)
    if unresolved:
        breaking.append("(paths): {} operation(s) resolve only with another spelling of the path".format(
            unresolved.group(1)))
    return compatible, breaking


def compare(doc, data, root):
    """Imports the new document without writing it and returns its differences for the module's actions"""
    compatible, breaking = [], []
    with tempfile.TemporaryDirectory(prefix="vendor-api-") as tmp:
        env = child_env(tmp)
        check_installed(doc["module"], root, env)
        suffix = Path(urllib.parse.urlsplit(doc["url"]).path).suffix
        with LoopbackDocument(data, suffix if re.fullmatch(r"\.\w{1,8}", suffix) else "") as source:
            for entry, actions in zip(import_entries(doc, root, source, env, tmp), action_sets(doc)):
                drift = compare_actions(entry, "{}:{}".format(doc["module"], actions), root, env, tmp)
                compatible += drift[0]
                breaking += drift[1]
    return compatible, breaking


def compare_actions(entry, actions, root, env, tmp):
    """Runs the importer for one entry of an import spec and returns the differences for one action set"""
    spec = Path(tmp) / "spec.json"
    command = ["qore", str(Path(root) / IMPORTER), "--dry-run", "--spec", str(spec), "--drift", actions]
    while True:
        spec.write_text(json.dumps({"documents": [entry]}))
        code, text = run(command, env, tmp, COMPARE_TIMEOUT)
        # the importer ends at the first operation that the new document does not have.  Import the others, so that
        # every difference is found: the comparison reports the actions of the missing operations
        missing = re.search(r'operation "([A-Z]+ /[^"]*)" was selected, but the document declares', text)
        if not missing or entry.get("ops"):
            break
        if "manifest" in entry:
            operations = manifest_operations(entry.pop("manifest"), env, tmp)
            entry["op"] = operations + [op for op in entry.get("op") or [] if op not in operations]
        if missing.group(1) not in entry["op"] or len(entry["op"]) == 1:
            break
        entry["op"].remove(missing.group(1))
    if code is None:
        raise ValueError("not finished after {} s".format(COMPARE_TIMEOUT))
    drift = parse_drift(text)
    if drift is None and code == QORE_EXCEPTION and importer_error(text):
        # the importer refuses the new document; what else differs in it is not known
        return [], ["(import): " + importer_error(text)]
    # the importer exits with 1 when it reports a breaking difference
    if drift is None or code != (1 if drift[1] else 0):
        raise ValueError("exit code {}: {}".format(code, last_error(text)))
    return drift


def check(doc, recorded, reviews, root, hosts, fetcher=fetch, comparer=compare):
    """Checks one document; returns its result"""
    result = {"module": doc["module"], "url": doc["url"], "recorded": recorded, "sha256": None, "notes": [],
              "compatible": [], "breaking": [], "known": []}
    # a review holds until the module is imported again: what is still different then is reported
    if any(review["recorded"] != recorded for review in reviews):
        result["notes"].append("the module was imported again: its older reviews in {} no longer count".format(CONFIG))
        reviews = [review for review in reviews if review["recorded"] == recorded]
    try:
        data = fetcher(doc["url"], hosts)
    except Gone as err:
        accepted = [review for review in reviews if review.get("gone")]
        result["status"] = KNOWN if accepted else GONE
        result["notes"].append("no document at the address ({}){}".format(
            err, ": " + accepted[0]["reason"] if accepted else ""))
        return result
    except Unreachable as err:
        result["status"] = UNREACHABLE
        result["notes"].append(str(err))
        return result
    result["sha256"] = hashlib.sha256(data).hexdigest()
    if result["sha256"] == recorded:
        result["status"] = UNCHANGED
    elif doc.get("checksum_only"):
        result["status"] = CHECKSUM_ONLY
        result["notes"].append(doc["checksum_only"])
    else:
        try:
            result["compatible"], breaking = comparer(doc, data, root)
        except Outdated as err:
            result["status"] = OUTDATED
            result["notes"].append(str(err))
            return result
        except (OSError, ValueError, KeyError, TypeError) as err:
            result["status"] = FAILED
            result["notes"].append(clean(err))
            return result
        known = {text for review in reviews for text in review.get("differences") or ()}
        breaking = list(dict.fromkeys(breaking))
        result["known"] = [text for text in breaking if text in known]
        result["breaking"] = [text for text in breaking if text not in known]
        result["status"] = BREAKING if result["breaking"] else KNOWN if result["known"] else COMPATIBLE
        stale = len(known - set(breaking))
        if stale:
            result["notes"].append("{} reviewed difference(s) are no longer there".format(stale))
    if result["status"] in (UNCHANGED, COMPATIBLE) and reviews:
        result["notes"].append("its reviews in {} can be removed".format(CONFIG))
    return result


def print_results(results):
    for result in results:
        print("{:<18} {} {}".format(result["status"], result["module"], result["url"]))
        for note in result["notes"]:
            print("    " + clean(note))
        if result["compatible"] or result["known"]:
            print("    {} compatible difference(s), {} reviewed breaking difference(s)".format(
                len(result["compatible"]), len(result["known"])))
        for text in result["breaking"]:
            print("    NEW BREAKING " + text)
    counts = {}
    for result in results:
        counts[result["status"]] = counts.get(result["status"], 0) + 1
    print("\n{} document(s): {}".format(len(results), ", ".join(
        "{} {}".format(count, status) for status, count in sorted(counts.items()))))


def exit_code(results):
    statuses = {result["status"] for result in results}
    if statuses & set(FAILURES):
        return 1
    return EX_UNAVAILABLE if statuses & set(UNAVAILABLE) else 0


def accept(root, config, results, reason, owner):
    """Records what the run found as reviewed, for a commit"""
    today = datetime.date.today().isoformat()
    reviews = config.setdefault("reviewed", [])
    for result in results:
        entry = {"module": result["module"], "url": result["url"]}
        if result["status"] == GONE:
            entry["gone"] = True
        elif result["status"] == BREAKING:
            entry.update(sha256=result["sha256"], differences=sorted(set(result["breaking"])))
        else:
            continue
        entry.update(recorded=result["recorded"], date=today, owner=owner, reason=reason)
        reviews.append(entry)
    (Path(root) / CONFIG).write_text(json.dumps(config, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def main(argv=None, root=ROOT, fetcher=fetch, comparer=compare):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--only", metavar="TEXT", help="check only the documents whose module or address has the text")
    parser.add_argument("--report", metavar="FILE", help="write the results as JSON")
    parser.add_argument("--accept", metavar="REASON", help="after a review: record the new breaking differences and the "
                        "addresses that are gone as reviewed, with today's date and this reason")
    parser.add_argument("--owner", metavar="OWNER", help="with --accept: who settles the differences, for example an "
                        "issue and its part")
    args = parser.parse_args(argv)
    if args.accept is not None and not args.accept.strip():
        parser.error("--accept needs a reason")
    if (args.accept is None) != (not (args.owner or "").strip()):
        parser.error("--accept and --owner are given together")
    try:
        recorded = recorded_documents(root)
        config = load_config(root, recorded)
    except ConfigError as err:
        print("ERROR: {}".format(err), file=sys.stderr)
        return 1
    docs = [doc for doc in config["documents"]
            if not args.only or args.only.lower() in (doc["module"] + " " + doc["url"]).lower()]
    if not docs:
        parser.error("no document matches --only")

    def one(doc):
        key = (doc["module"], doc["url"])
        reviews = [item for item in config.get("reviewed") or [] if (item["module"], item["url"]) == key]
        return check(doc, recorded[key], reviews, root, config["hosts"], fetcher, comparer)

    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("QORE_VENDOR_CHECK_JOBS") or 2)) as pool:
        results = list(pool.map(one, docs))
    print_results(results)
    if args.report:
        Path(args.report).write_text(json.dumps(results, indent=2) + "\n")
    if args.accept:
        accept(root, config, results, args.accept.strip(), args.owner.strip())
    return exit_code(results)


if __name__ == "__main__":
    sys.exit(main())
