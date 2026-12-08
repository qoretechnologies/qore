#!/usr/bin/env python3
"""Every client that qlib creates from another client gets the URL path mask of that client (qore#8810).

A REST client can have a URL path mask (RestClientIo::setUrlPathMask(), RestClient::setUrlPathMask()), which masks the
secret segments of its URL paths in its exceptions and logs.  A client created from another client (from its options,
getConstructorOptions(), from its URL, getUrl(), or with its connection manager, getConnectionManager()) masks as that
client does only if it is created with the url_path_mask_source constructor option of RestClientIo, or is given the
mask with RestClientIo::inheritUrlPathMaskFrom().  The mask itself is given to no code outside of the client classes.

The check finds the methods of the classes in qlib (.qm and .qc files) that call getConstructorOptions() or
getConnectionManager() on another object and create an object (new, create_object() or a declaration with arguments),
or that create an object in a statement that calls getUrl() on another object, and fails for each one that neither
uses url_path_mask_source or inheritUrlPathMaskFrom() nor creates only objects of classes whose constructors do, and
that ALLOWED does not list with its reason.  It also fails if a client class has a method that gives the mask out.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_lent_connection_source as lent  # noqa: E402
from test_lent_connection_source import CREATE_RE, strip_code  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a call that derives a client from another object's options or manager
DERIVE_RE = re.compile(r"[\w)\]]\s*\.\s*(getConstructorOptions|getConnectionManager)\s*\(")
# a call of getUrl() on another object
URL_RE = re.compile(r"[\w)\]]\s*\.\s*getUrl\s*\(")
# the mechanism; the option is a string, which strip_code() empties, so it is replaced by a token first
OPTION_TOKEN = "URL_PATH_MASK_SOURCE_OPTION"
MECHANISM_RE = re.compile(r"\b" + OPTION_TOKEN + r"\b|\binheritUrlPathMaskFrom\s*\(")
# the class that an object creation statement creates
CREATED_RE = re.compile(r"\bnew\s+([A-Za-z_][\w:]*)|^\s*([A-Z][\w:]*)(?:<[^>;]*>)?\s+[a-z_]\w*\s*\(", re.M)

# methods that call getConstructorOptions(), getConnectionManager() or getUrl() on another object and create objects
# that are not clients derived from it: (file relative to qlib, class, method) -> reason
ALLOWED = {
    ("RestClientIo.qm", "RestClientIo", "copyWithUrl"):
        "copies the client with its mask (copyUrlPathMaskIntern())",
    ("BedrockRestClient.qm", "BedrockRestConnection", "pingImpl"):
        "the control-plane client of the connection's ping, created from the connection, not from a masked client",
    ("ServerSentEventClient/ServerSentEventClientDataProviderBase.qc", "ServerSentEventClientDataProviderBase",
     "getAsyncClient"):
        "an SSE client, which has no URL path mask",
    # the request operations of a client use its own manager and create connectors and poll operations of the client,
    # whose errors leave through the request paths of the client, which mask them
    ("RestClientIo.qm", "RestClientIoAsyncRequestOperation", "resendAfter"):
        "a connector of the client itself, on its manager",
    ("RestClientIo.qm", "RestClientIoAsyncRequestOperation", "continuePollIntern"):
        "a connector of the client itself, on its manager",
    ("RestClientIo.qm", "RestClientIoSseObservableStartOperation", "start"):
        "a poll operation of the client itself, on its manager",
    ("RestClientIo.qm", "RestClientIoSseObservableStartOperation", "handleResponseStart"):
        "a connector of the client itself, on its manager",
}


_scans = {}


def scan(path):
    """Returns lent.scan() of a source in which the url_path_mask_source option is a token, and its stripped lines"""
    if path not in _scans:
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d) / path.name
            src = path.read_text(errors="replace")
            src = re.sub(r"[\"']url_path_mask_source[\"']", OPTION_TOKEN, src)
            src = re.sub(r"\.url_path_mask_source\b", "." + OPTION_TOKEN, src)
            tmp.write_text(src)
            _scans[path] = lent.scan(tmp) + (strip_code(src).split("\n"),)
    return _scans[path]


def qlib_sources(root=QLIB):
    return sorted(p for p in root.rglob("*.q[mc]") if p.is_file())


def created_classes(stmt):
    """Returns the names (without namespace) of the classes that a statement creates"""
    return [(m.group(1) or m.group(2)).split("::")[-1] for m in CREATED_RE.finditer(stmt)]


def inheriting_classes(files):
    """Returns the classes whose constructors use the mechanism"""
    rv = set()
    for path in files:
        result = scan(path)
        lines = result[3]
        for cls, method, line, body in result[2]:
            if method != "constructor":
                continue
            # the header, with the arguments of the base class constructors, from the line that declares it
            start = line - 1
            while start > 0 and "constructor(" not in lines[start]:
                start -= 1
            header = "\n".join(lines[start:line])
            if MECHANISM_RE.search(header + body):
                rv.add(cls)
    return rv


def find_unmasked(files, root=QLIB, allowed=ALLOWED):
    """Returns the derivation sites without the mechanism, and the entries of the allowed list that are not found"""
    inheriting = inheriting_classes(files)
    found = []
    seen = set()
    for path in files:
        rel = path.relative_to(root).as_posix()
        for cls, method, line, body in scan(path)[2]:
            stmts = body.split(";")
            creating = [s for s in stmts if CREATE_RE.search(s)]
            if not creating:
                continue
            derives = DERIVE_RE.search(body) or any(URL_RE.search(s) for s in creating)
            if not derives:
                continue
            key = (rel, cls, method)
            if key in allowed:
                seen.add(key)
                continue
            if MECHANISM_RE.search(body):
                continue
            if all(c in inheriting for s in creating for c in created_classes(s)) \
                    and all(created_classes(s) for s in creating):
                continue
            found.append(f"qlib/{rel}:{line}: {cls}::{method}()")
    return found, sorted(set(allowed) - seen)


class DerivedClientUrlPathMaskTest(unittest.TestCase):
    maxDiff = None

    def test_derived_clients_get_the_mask(self):
        found, stale = find_unmasked(qlib_sources())
        self.assertEqual([], found, "create the client with the url_path_mask_source option of RestClientIo, or "
                         "give it the mask with RestClientIo::inheritUrlPathMaskFrom()")
        self.assertEqual([], stale, "entries of ALLOWED that the scan no longer finds")

    def test_known_sites_are_found(self):
        # the scan sees the sites that derive clients, which use the mechanism
        files = qlib_sources()
        found, _ = find_unmasked(files, allowed={})
        sites = {f.split(": ", 1)[1] for f in find_unmasked(files, allowed={})[0]}
        self.assertTrue(sites >= {"RestClientIo::copyWithUrl()"}, found)
        mechanism = set()
        for path in files:
            for cls, method, _line, body in scan(path)[2]:
                if MECHANISM_RE.search(body):
                    mechanism.add(f"{cls}::{method}()")
        for site in ("LinkedInDataProviderBase::getRestClientForGenericCallImpl()",
                     "LinkedInDataProviderBase::getUploadClient()",
                     "LinkedInOrganizationsDataProviderBase::getRestClientForGenericCallImpl()",
                     "GoogleCloudStorageDataProviderBase::getRestClientForGenericCallImpl()",
                     "GoogleDocumentAiDataProviderCommon::recreateClient()",
                     "DiscordDataProviderBase::getAsyncClient()",
                     "ServiceNowRestDataProviderBase::getAsyncClient()",
                     "CdsRestDataProviderBase::getAsyncClient()",
                     "FhirRestDataProviderBase::getAsyncClient()",
                     "EmpathicBuildingDataProviderBase::getAsyncClient()",
                     "RestIoSupport::getAsyncClient()",
                     "RestClientSyncSseStream::constructor()",
                     "AnthropicSseStream::constructor()",
                     "BedrockEndpointRestClientIo::constructor()"):
            self.assertIn(site, mechanism)
        self.assertIn("BedrockEndpointRestClientIo", inheriting_classes(files))

    def test_mask_not_given_out(self):
        # no method copies the mask to another object, and the getter of RestClientIo is private:internal
        for path in qlib_sources():
            src = strip_code(path.read_text(errors="replace"))
            self.assertFalse("copyUrlPathMaskTo" in src, str(path))
        src = strip_code((QLIB / "RestClientIo.qm").read_text())
        self.assertRegex(src, r"private:internal \*code<string\(string\)> getUrlPathMask\(\)")
        self.assertRegex(src, r"final inheritUrlPathMaskFrom\(object source\)")

    def test_detects_new_site(self):
        # a fail-first check of the scanner on sources with derivation sites with and without the mechanism
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "X.qc").write_text("""
public class XProvider {
    #! getConstructorOptions() in a comment
    static XClientIo bad(XClient rest) {
        XClientIo rv(rest.getConstructorOptions());
        return rv;
    }

    static XClientIo badOpts(XClient rest) {
        hash<auto> opts = rest.getConstructorOptions();
        opts.token = "t";
        return new XClientIo(opts);
    }

    XClientIo badUrl() {
        return new XClientIo({"url": rest.getUrl()});
    }

    XClientIo badMgr() {
        return new XClientIo({"url": "x"}, rest.getConnectionManager());
    }

    static XClientIo good(XClient rest) {
        XClientIo rv(rest.getConstructorOptions() + {"url_path_mask_source": rest});
        return rv;
    }

    static XClientIo goodLater(XClient rest) {
        XClientIo rv(rest.getConstructorOptions());
        rv.inheritUrlPathMaskFrom(rest);
        return rv;
    }

    static XRouter router(XClientIo rest) {
        return new XRouter(rest.getConstructorOptions(), rest.getConnectionManager(), rest);
    }

    string notCreating() {
        return rest.getUrl();
    }
}

public class XRouter {
    constructor(hash<auto> opts, object mgr, object src) : XClientIo(opts + {"url_path_mask_source": src}, mgr) {
    }
}
""")
            files = qlib_sources(root)
            found, stale = find_unmasked(files, root, {})
            self.assertEqual(["qlib/X.qc:4: XProvider::bad()", "qlib/X.qc:9: XProvider::badOpts()",
                              "qlib/X.qc:15: XProvider::badUrl()", "qlib/X.qc:19: XProvider::badMgr()"], found)
            self.assertEqual([], stale)
            # an allowed entry that is not found is reported
            self.assertEqual([("X.qc", "XProvider", "gone")],
                             find_unmasked(files, root, {("X.qc", "XProvider", "gone"): "reason"})[1])


if __name__ == "__main__":
    unittest.main()
