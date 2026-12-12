#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

/*  The child process of ServiceDiscoveryTrust.qtest: makes the discovery requests of the CDS and Confluence clients to
    the discovery server of the test (the URL given as its argument) without CA options, so that they are verified with
    the default trust of the process (SSL_CERT_FILE, which the parent sets to the CA of the server), and with a
    verification opt-out, which is not used; writes the result of each request as a JSON hash to its standard output
    (qore#9124)
*/

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires json
%requires RestClient
%requires CdsRestClient
%requires ConfluenceRestClient

string url = ARGV[0];
hash<auto> rv;
hash<string, code> calls = {
    "CDS": *hash<auto> sub (*hash<auto> tls_opts) {
        return CdsRestClientBase::discoverInstanceOptions("tok", NOTHING, NOTHING, tls_opts, url);
    },
    "Confluence": *hash<auto> sub (*hash<auto> tls_opts) {
        return ConfluenceRestClientBase::discoverSiteOptions("tok", NOTHING, tls_opts, url);
    },
};
foreach hash<auto> i in (calls.pairIterator()) {
    foreach *hash<auto> tls_opts in (NOTHING, {"ssl_verify_cert": False}) {
        string key = i.key + (tls_opts ? ": opt-out" : ": none");
        try {
            rv{key} = {"url": i.value(tls_opts).url};
        } catch (hash<ExceptionInfo> ex) {
            rv{key} = {"err": ex.err, "desc": ex.desc};
        }
    }
}
print(make_json(rv) + "\n");
