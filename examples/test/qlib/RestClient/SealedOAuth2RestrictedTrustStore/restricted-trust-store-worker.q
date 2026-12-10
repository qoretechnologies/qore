#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of SealedOAuth2RestrictedTrustStore.qtest: a Program restricted from external information in a sandbox,
# and an unrestricted one, create sealed OAuth2 credentials without CA certificates and make a token request to a TLS
# endpoint of this process; the default CA locations are changed after the first restricted use; RestClient is library
# code here (the module path of the environment); arguments: the mode ("first-use-trusted": the endpoint's CA is
# trusted by default at the first restricted use, and not afterwards; "none-at-first-use": no CA certificate is
# trusted by default at the first restricted use, and the endpoint's CA is afterwards) and the endpoint's certificate
# and key in PEM format; prints one "<kind>/<case>=<result>" line per check: the access token, or the error

%modern
%no-child-restrictions

%requires Mime
%requires json
%requires HttpServer
%requires RestClient

#! the code of the calling Programs
const CallerSource = "%requires RestClient

# creates credentials for the endpoint; returns the access token of a token request, or the error, with its
# description when desc is true
string sub token(int port, *string ca_pem, *bool desc) {
    try {
        hash<auto> opts = {
            \"client_id\": \"client-9153\",
            \"client_secret\": \"secret-9153\",
            \"token_url\": sprintf(\"https://127.0.0.1:%d/token\", port),
            \"grant_types\": (\"client_credentials\",),
        };
        if (ca_pem) {
            opts.ssl_trust_store = new SSLTrustStore((new SSLCertificate(ca_pem),));
        }
        SealedOAuth2Credentials creds(opts);
        return creds.requestToken({\"grant_type\": \"client_credentials\"}).access_token;
    } catch (hash<ExceptionInfo> ex) {
        return desc ? ex.err + \": \" + ex.desc : ex.err;
    }
}
";

#! the token endpoint
class TokenHandler inherits AbstractHttpRequestHandler {
    hash<auto> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return makeResponse(200, make_json({"access_token": "tok", "token_type": "Bearer", "expires_in": 3600}),
            {"Content-Type": MimeTypeJson});
    }
}

Program sub make_program(bool restricted) {
    Program p(PO_MODERN | (restricted ? PO_NO_EXTERNAL_INFO : 0));
    if (restricted) {
        # the network only: the token request reads no file
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(CallerSource, "restricted-trust-store-caller");
    return p;
}

string mode = ARGV[0];
string pem = ARGV[1];
string pem_text = ReadOnlyFile::readTextFile(pem);
string no_file = ENV.SSL_CERT_FILE;
bool first_trusted = mode == "first-use-trusted";

HttpServer server(<HttpServerOptionInfo>{});
on_exit server.stop();
server.setHandler("token", "/token", NOTHING, new TokenHandler());
int port = server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0,
    "cert": new SSLCertificate(pem_text), "key": new SSLPrivateKey(pem_text)}).port;

Program restricted = make_program(True);
Program unrestricted = make_program(False);

# the default CA locations at the first restricted use
setenv("SSL_CERT_FILE", first_trusted ? pem : no_file);
if (first_trusted) {
    printf("restricted/first=%s\n", restricted.callFunction("token", port));
} else {
    string err = restricted.callFunction("token", port, NOTHING, True);
    printf("restricted/first=%s\n", (err =~ x/^([^:]+)/)[0]);
    # the error does not name the default CA locations
    printf("restricted/error-names-location=%s\n", err =~ /no-such-file|\// ? "yes: " + err : "no");
}

# the default CA locations afterwards
setenv("SSL_CERT_FILE", first_trusted ? no_file : pem);
printf("restricted/second=%s\n", restricted.callFunction("token", port));
printf("unrestricted/token=%s\n", unrestricted.callFunction("token", port));
# CA certificates that the restricted code gives are used as given
printf("restricted-given-ca/token=%s\n", restricted.callFunction("token", port, pem_text));
