# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the CredentialExchangeTls-<n>.qtest tests: each runs one part of them, so that each takes a short
# time, and together they run every case (see addPartCase())

#! The code of a sandboxed borrower that creates providers from the clients that the host lends it
const BorrowerCode = "%modern
%requires RestClientIo
%requires GoogleCloudStorageRestClient
%requires GoogleCloudStorageDataProvider
%requires VertexAiDataProvider
string sub gcs(GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo c) {
    try {
        GoogleCloudStorageDataProvider::GoogleCloudStorageDataProvider dp({\"gcp_project_id\": \"p\",
            \"restclient\": c});
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}
auto sub gcsOptions(GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo c) {
    return c.getConstructorOptions();
}
string sub vertex(RestClientIo::RestClientIo c) {
    try {
        VertexAiDataProvider::VertexAiDataProvider dp({\"gcp_project_id\": \"p\", \"restclient\": c});
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}
";

#! A local TLS endpoint that answers token requests with a token and every other request with an error
/** The servers have no QUIC listener, so that a request has one connection and one outcome (qore#8896)
*/
class TokenEndpoint inherits AbstractHttpRequestHandler {
    public {
        string url;
    }

    private {
        HttpServer server;
        *LoopbackTcpOnlyListenerGuard udp_guard;
        Mutex m();
        int hits = 0;
    }

    constructor(string cert, string key) {
        server = new HttpServer(<HttpServerOptionInfo>{
            "logger": new Logger("credential-tls", LoggerLevel::getLevelInfo()),
        });
        server.setDefaultHandler("all", self);
        # the clients also try HTTP/3: the UDP port is held, so that no HTTP/3 server of a test that runs at the same
        # time answers them
        udp_guard = new LoopbackTcpOnlyListenerGuard(server, <HttpListenerOptionInfo>{
            "cert": new SSLCertificate(cert),
            "key": new SSLPrivateKey(key),
        });
        url = sprintf("https://localhost:%d", udp_guard.port);
    }

    destructor() {
        delete server;
    }

    hash<auto> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        if (TestConnectionCount::foreignTcpRequest(cx)) {
            return <HttpResponseInfo>{"code": 404};
        }
        {
            AutoLock al(m);
            ++hits;
        }
        if (hdr.path =~ /token/) {
            return makeResponse(200, make_json({"access_token": "tok", "token_type": "Bearer", "expires_in": 3600}),
                {"Content-Type": MimeTypeJson});
        }
        return makeResponse(400, make_json({"error": {"message": "test endpoint"}}), {"Content-Type": MimeTypeJson});
    }

    int getHits() {
        AutoLock al(m);
        return hits;
    }
}

#! A local endpoint that answers the credential requests of the AWS IMDSv2 and ECS endpoints, the GCP metadata server
#! and the Azure managed-identity endpoint
/** The servers have no QUIC listener, so that a request has one connection and one outcome (qore#8896)
*/
class CredentialEndpoint inherits AbstractHttpRequestHandler {
    public {
        string url;
    }

    private {
        HttpServer server;
        *LoopbackTcpOnlyListenerGuard udp_guard;
        Mutex m();
        int hits = 0;
        #! the base URL that every request is redirected to, if any
        *string redirect_to;
    }

    #! Creates a TLS endpoint with the given certificate and key, or a plain HTTP endpoint without them
    /** @param cert the certificate of a TLS endpoint
        @param key the key of a TLS endpoint
        @param redirect_to the base URL that every request is redirected to with the same path, if any
    */
    constructor(*string cert, *string key, *string redirect_to) {
        self.redirect_to = redirect_to;
        server = new HttpServer(<HttpServerOptionInfo>{
            "logger": new Logger("credential-endpoint", LoggerLevel::getLevelInfo()),
        });
        server.setDefaultHandler("all", self);
        if (!cert) {
            url = sprintf("http://localhost:%d", add_loopback_listeners(server, {"enable_h3": False}));
            return;
        }
        # the clients also try HTTP/3: the UDP port is held, so that no HTTP/3 server of a test that runs at the same
        # time answers them
        udp_guard = new LoopbackTcpOnlyListenerGuard(server, <HttpListenerOptionInfo>{
            "cert": new SSLCertificate(cert),
            "key": new SSLPrivateKey(key),
        });
        url = sprintf("https://localhost:%d", udp_guard.port);
    }

    destructor() {
        delete server;
    }

    hash<auto> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        if (TestConnectionCount::foreignTcpRequest(cx)) {
            return <HttpResponseInfo>{"code": 404};
        }
        {
            AutoLock al(m);
            ++hits;
        }
        if (redirect_to) {
            return makeResponse(307, "", {"Location": redirect_to + (hdr.path =~ /^\// ? "" : "/") + hdr.path});
        }
        string path = hdr.path;
        path =~ s/\?.*$//;
        path =~ s/^\///;
        switch (path) {
            case "latest/api/token":
                return makeResponse(200, "imds-session", {"Content-Type": MimeTypeText});
            case "latest/meta-data/iam/security-credentials/":
                return makeResponse(200, "test-role\n", {"Content-Type": MimeTypeText});
            case "latest/meta-data/iam/security-credentials/test-role":
            case "ecs-credentials":
                return makeResponse(200, make_json({"AccessKeyId": "ASIA-ENDPOINT", "SecretAccessKey": "s",
                    "Token": "t"}), {"Content-Type": MimeTypeJson});
            case "computeMetadata/v1/instance/service-accounts/default/token":
            case "metadata/identity/oauth2/token":
            # the token exchanges of a credential file and the Entra client-credentials exchange of tenant "t"
            case "token":
            case "t/oauth2/v2.0/token":
                return makeResponse(200, make_json({"access_token": "endpoint-tok", "token_type": "Bearer",
                    "expires_in": 3600}), {"Content-Type": MimeTypeJson});
        }
        return makeResponse(404, make_json({"error": "not found"}), {"Content-Type": MimeTypeJson});
    }

    int getHits() {
        AutoLock al(m);
        return hits;
    }
}

#! Gives the tests the TLS options of the Entra token exchange of a direct Azure OpenAI client
class AzureClientProbe inherits AzureOpenAiRestClient::AzureOpenAiRestClientIo {
    constructor(hash<auto> opts) : AzureOpenAiRestClientIo(opts) {
    }

    *hash<auto> entraTls() {
        return tls_trust;
    }
}

#! Gives the tests the IAM client of the signed-URL provider
class SignedUrlProbe inherits GoogleCloudStorageCreateSignedUrlDataProvider {
    constructor(*hash<auto> options) : GoogleCloudStorageCreateSignedUrlDataProvider(options) {
    }

    constructor(GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo rest, hash<GcsAuthContext> auth)
            : GoogleCloudStorageCreateSignedUrlDataProvider(rest, auth) {
    }

    RestClientIo::RestClientIo iam() {
        return getIamClient();
    }
}

#! Gives the tests the token of the Cloud Storage data provider
class GcsProbe inherits GoogleCloudStorageDataProvider::GoogleCloudStorageDataProvider {
    constructor(*hash<auto> options) : GoogleCloudStorageDataProvider(options) {
    }

    string token() {
        return getStorageToken();
    }
}

#! Gives the tests the auth header of the Vertex AI data provider
class VertexDpProbe inherits VertexAiDataProvider::VertexAiDataProvider {
    constructor(*hash<auto> options) : VertexAiDataProvider(options) {
    }

    hash<auto> authHeader() {
        return getAuthHeader();
    }
}

#! Gives the tests the client of the Document AI data provider
class DocumentAiProbe inherits GoogleDocumentAiDataProvider::GoogleDocumentAiDataProvider {
    constructor(*hash<auto> options) : GoogleDocumentAiDataProvider(options) {
    }

    GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo client() {
        return rest;
    }
}

class CredentialExchangeTlsBase inherits QUnit::Test {
    private {
        *TmpDir tmp;
        *ServiceTlsPki pki;
        #! the service endpoint: a certificate of the test CA
        *TokenEndpoint trusted;
        #! the token endpoint: a certificate of an unknown issuer
        *TokenEndpoint unknown;
        #! a service-account file whose token endpoint is the unknown endpoint
        string sa_file;
        #! a credential endpoint with a certificate of an unknown issuer
        *CredentialEndpoint cred_unknown;
        #! a credential endpoint with a certificate of the test CA
        *CredentialEndpoint cred_trusted;
        #! a plain HTTP credential endpoint
        *CredentialEndpoint cred_plain;
        #! a credential endpoint with a certificate of an unknown issuer that redirects to the plain HTTP endpoint
        *CredentialEndpoint cred_redirect;
        #! the number of credential files written by credentialFile()
        int cred_files = 0;
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;

        addPartCase(1, "the options of a credential exchange", \optionsTest());
        addPartCase(1, "the TLS options and cache key parts of a credential request", \credentialRequestTlsTest());
        addPartCase(1, "the direct Azure OpenAI client", \azureClientTest());
        addPartCase(1, "the IAM client of the signed-URL provider", \signedUrlTest());
        addPartCase(1, "the IAM client of a signed-URL provider with a given credential context",
            \signedUrlContextTest());
        addPartCase(1, "the Document AI token exchange under the Tolerant mode", \documentAiTest());
        addPartCase(1, "the Cloud Storage and Vertex AI token exchanges under the Tolerant mode", \gcsVertexTest());
        addPartCase(1, "the Cloud Storage and Vertex AI token exchanges of a pinned client are verified",
            \gcsPinTest());
        addPartCase(1, "the client and the credential context of a signed-URL provider are combined",
            \signedUrlCombinedTest());
        addPartCase(1, "a sandboxed borrower creates providers from lent clients", \borrowerTest());
        addPartCase(1, "the instance and container credential endpoints over https", \credentialEndpointTest());
        addPartCase(2, "the instance and container credential endpoints of the AWS clients over https",
            \awsCredentialEndpointClientTest());
        addPartCase(1, "the instance and container credential endpoints over plain HTTP", \plainCredentialEndpointTest());
        addPartCase(2, "a credential endpoint URL without a scheme is reached over https",
            \noSchemeCredentialEndpointTest());
        addPartCase(1, "the instance and container credential endpoints do not follow redirects",
            \redirectCredentialEndpointTest());
        addPartCase(1, "the credential and token exchanges do not follow redirects", \redirectTokenExchangeTest());
        addPartCase(2, "a cached token is served only to a request with the TLS settings it was fetched with",
            \tokenCacheTlsTest());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        # no ambient credentials are used
        setenv("QORE_GCP_ADC_DISABLED", "1");
        if (*string reason = ServiceTlsPki::unavailable()) {
            printf("TLS handshake cases are skipped: %s\n", reason);
            return;
        }
        tmp = new TmpDir("credential-tls-");
        pki = new ServiceTlsPki(tmp.path);
        trusted = new TokenEndpoint(pki.localhost_cert, pki.localhost_key);
        unknown = new TokenEndpoint(TestCertificates::CertPem, TestCertificates::KeyPem);
        cred_unknown = new CredentialEndpoint(TestCertificates::CertPem, TestCertificates::KeyPem);
        cred_trusted = new CredentialEndpoint(pki.localhost_cert, pki.localhost_key);
        cred_plain = new CredentialEndpoint();
        cred_redirect = new CredentialEndpoint(TestCertificates::CertPem, TestCertificates::KeyPem, cred_plain.url);
        # with a forced JIT mode, the code of the client and of the servers is compiled in the first request, which is
        # no part of what the tests check, and a token exchange has a fixed time limit: these requests have their own
        foreach TokenEndpoint endpoint in ((unknown, trusted)) {
            int before = endpoint.getHits();
            RestClientIo::RestClientIo rest({"url": endpoint.url, "data": "url", "timeout": 600000,
                "connect_timeout": 600000, "max_redirects": 0, "ssl_verify_cert": False});
            rest.restPost("/token", {"grant_type": "test"}, {"Content-Type": "application/x-www-form-urlencoded"});
            if (endpoint.getHits() == before) {
                throw "TEST-SETUP-ERROR", "the first request did not reach the token endpoint";
            }
        }
        sa_file = tmp.path + "/sa.json";
        File f();
        f.open2(sa_file, O_CREAT | O_EXCL | O_WRONLY, 0600);
        f.write(make_json({"type": "service_account", "client_email": "sa@example.invalid",
            "private_key": pki.rsa_key, "token_uri": unknown.url + "/token"}));
        f.close();
    }

    globalTearDown() {
        delete trusted;
        delete unknown;
        delete cred_unknown;
        delete cred_trusted;
        delete cred_redirect;
        delete cred_plain;
        delete pki;
        delete tmp;
    }

    optionsTest() {
        SSLCertificate pin(TestCertificates::CertPem);
        # a setting that turns verification on: ssl_verify_cert is read as a boolean value, as by
        # rest_service_tls_options() and by rest_tls_options_for_url() for a pinned client (a bool, an int or a strict
        # boolean string, qore#8875), and only a true one turns verification on
        foreach auto on in ((True, 1, "1", "true", "yes")) {
            assertEq({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True},
                RestClient::rest_credential_tls_options({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": on}),
                sprintf("ssl_verify_cert %y", on));
            # ... the same as rest_tls_options_for_url() gives a pinned client for another origin
            assertEq(RestClient::rest_tls_options_for_url({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": on,
                "ssl_pinned_cert": pin}, "https://api.example.com", "https://auth.example.com/token"),
                RestClient::rest_credential_tls_options({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": on,
                    "ssl_pinned_cert": pin}), sprintf("for_url, ssl_verify_cert %y", on));
        }
        # a false value, also the strings "false" and "no", is an opt-out, which is never given to the exchange: it
        # applies only to the client's own origin, so the exchange is verified (qore#9124)
        foreach auto off in ((False, 0, "0", "false", "no")) {
            assertEq({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True},
                RestClient::rest_credential_tls_options({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": off}),
                sprintf("ssl_verify_cert %y", off));
            # ... while a pin always turns it on, as rest_tls_options_for_url() does for a pinned client's other
            # origin (qore#8723): the opt-out is not given, but verification is
            assertEq({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True},
                RestClient::rest_credential_tls_options({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": off,
                    "ssl_pinned_cert": pin}), sprintf("pin, ssl_verify_cert %y", off));
            # ... the same as rest_tls_options_for_url() gives a pinned client for another origin
            assertEq(RestClient::rest_tls_options_for_url({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": off,
                "ssl_pinned_cert": pin}, "https://api.example.com", "https://auth.example.com/token"),
                RestClient::rest_credential_tls_options({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": off,
                    "ssl_pinned_cert": pin}), sprintf("for_url, ssl_verify_cert %y", off));
        }
        # a value that is not a boolean value, also an empty or a whitespace-only string, is refused by both
        # functions, also with a pin, as by rest_service_tls_options(): rest_credential_tls_options() converts
        # ssl_verify_cert before it checks the pin, and rest_tls_options_for_url() checks the values of the opt-outs of
        # a pinned client for another origin although it does not return them (qore#8875)
        foreach auto bad in (("maybe", "", " ", 1.0, 1.5, (), (1,), {"a": 1})) {
            assertThrows("RESTCLIENT-ERROR", "ssl_verify_cert",
                \RestClient::rest_credential_tls_options(), ({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": bad},),
                sprintf("ssl_verify_cert %y", bad));
            assertThrows("RESTCLIENT-ERROR", "ssl_verify_cert",
                \RestClient::rest_credential_tls_options(), ({"ssl_verify_cert": bad, "ssl_pinned_cert": pin},),
                sprintf("pin, ssl_verify_cert %y", bad));
            assertThrows("RESTCLIENT-ERROR", "ssl_verify_cert", \RestClient::rest_tls_options_for_url(),
                ({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": bad, "ssl_pinned_cert": pin},
                    "https://api.example.com", "https://auth.example.com/token"),
                sprintf("for_url, ssl_verify_cert %y", bad));
        }
        assertEq({"ssl_verify_cert": True}, RestClient::rest_credential_tls_options({"ssl_verify_mode":
            SSL_VERIFY_PEER, "ssl_verify_cert": False}));
        assertEq({"ssl_ca_path": "/ca"}, RestClient::rest_credential_tls_options({"ssl_ca_file": "",
            "ssl_ca_path": "/ca"}), "an empty trust option gives no trust");
        # the opt-outs, the pin and the client certificate are never given; the pin turns verification on
        assertEq({"ssl_verify_cert": True}, RestClient::rest_credential_tls_options({"ssl_verify_mode":
            SSL_VERIFY_NONE, "accept_all_certs": True, "ssl_pinned_cert": pin,
            "ssl_cert_data": TestCertificates::CertPem, "ssl_key_data": TestCertificates::KeyPem}));
        # the opt-outs turn verification on too: they apply only to the client's own origin (qore#9124)
        assertEq({"ssl_verify_cert": True}, RestClient::rest_credential_tls_options({"ssl_verify_mode":
            SSL_VERIFY_NONE, "accept_all_certs": True, "ssl_cert_data": TestCertificates::CertPem,
            "ssl_key_data": TestCertificates::KeyPem}));
        assertEq({"ssl_verify_cert": True}, RestClient::rest_credential_tls_options({"accept_all_certs": True}));
        assertEq({"ssl_verify_cert": True},
            RestClient::rest_credential_tls_options({"ssl_verify_mode": SSL_VERIFY_FAIL_IF_NO_PEER_CERT}));
        # a client certificate alone gives nothing: the exchange follows the process-wide mode
        assertEq(NOTHING, RestClient::rest_credential_tls_options({"ssl_cert_data": TestCertificates::CertPem,
            "ssl_key_data": TestCertificates::KeyPem}));
    }

    credentialRequestTlsTest() {
        TlsVerifyMode mode = get_global_tls_verify_mode();
        on_exit set_global_tls_verify_mode(mode);
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        # plain HTTP: no TLS options, one key part, whatever the client's TLS options are
        assertEq(<RestCredentialRequestTls>{"key": ("plain",)},
            rest_credential_request_tls("http", {"ssl_verify_cert": True, "ssl_ca_file": "/ca.pem"}, "ERR"));
        # https: the options of rest_credential_tls_options() and the parts that name them
        assertEq(<RestCredentialRequestTls>{"tls": {}, "key": ("unverified", "", "", "")},
            rest_credential_request_tls("https", NOTHING, "ERR"));
        assertEq(<RestCredentialRequestTls>{"tls": {"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True},
            "key": ("verified", "", "value:/ca.pem", "")},
            rest_credential_request_tls("HTTPS", {"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True}, "ERR"));
        # a pin only turns verification on; an opt-out and a client certificate are not taken
        SSLCertificate pin(TestCertificates::CertPem);
        assertEq(("verified", "", "", ""), rest_credential_request_tls("https", {"ssl_pinned_cert": pin,
            "ssl_cert_data": TestCertificates::CertPem}, "ERR").key);
        # an opt-out is not taken and applies only to the client's own origin: the request is verified under the
        # Tolerant process-wide mode too (qore#9124)
        assertEq(<RestCredentialRequestTls>{"tls": {"ssl_verify_cert": True}, "key": ("verified", "", "", "")},
            rest_credential_request_tls("https", {"ssl_verify_cert": False, "accept_all_certs": True}, "ERR"));
        assertEq(("unverified", "", "", ""), rest_credential_request_tls("https",
            {"ssl_cert_data": TestCertificates::CertPem}, "ERR").key);
        # a trust store by its identity
        SSLTrustStore store(new SSLCertificate(TestCertificates::CertPem));
        assertEq(("unverified", "store:" + store.getId(), "", ""),
            rest_credential_request_tls("https", {"ssl_trust_store": store}, "ERR").key);
        # the Strict process-wide mode turns verification on in the options and the key
        set_global_tls_verify_mode(TlsVerifyMode::Strict);
        assertEq(<RestCredentialRequestTls>{"tls": {"ssl_verify_cert": True}, "key": ("verified", "", "", "")},
            rest_credential_request_tls("https", NOTHING, "ERR"));
        # a trust option of another type raises the caller's error
        assertThrows("ERR", "unsupported type", \rest_credential_request_tls(), ("https", {"ssl_ca_file": 1}, "ERR"));
    }

    azureClientTest() {
        hash<auto> opts = {"url": "https://example.openai.azure.com",
            "azure_auth_mode": AzureOpenAiRestClient::AuthModeEntraClientCredentials,
            "azure_tenant_id": "t", "azure_client_id": "c", "azure_client_secret": "s"};
        SSLCertificate pin(TestCertificates::CertPem);
        AzureClientProbe probe(opts + {"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True, "ssl_pinned_cert": pin,
            "ssl_cert_data": TestCertificates::CertPem, "ssl_key_data": TestCertificates::KeyPem});
        assertEq({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True}, probe.entraTls());
        probe = new AzureClientProbe(opts + {"ssl_ca_path": "/ca", "ssl_verify_mode": SSL_VERIFY_PEER});
        assertEq({"ssl_ca_path": "/ca", "ssl_verify_cert": True}, probe.entraTls());
        # an opt-out applies only to the client's own origin: the exchange is verified (qore#9124)
        probe = new AzureClientProbe(opts + {"ssl_ca_file": "/ca.pem", "ssl_verify_cert": False});
        assertEq({"ssl_ca_file": "/ca.pem", "ssl_verify_cert": True}, probe.entraTls());
    }

    signedUrlTest() {
        SignedUrlProbe su({"gcp_project_id": "p", "restclient_options": {"ssl_ca_file": "/ca.pem",
            "ssl_verify_cert": True}});
        hash<auto> opts = su.iam().getConstructorOptions();
        assertEq("/ca.pem", opts.ssl_ca_file);
        assertEq(True, opts.ssl_verify_cert);
        # the IAM client, whose requests carry the bearer token, does not follow redirects (qore#9035)
        assertEq(0, opts.max_redirects);
        # an opt-out is not taken: it applies only to the client's own origin, so the IAM client verifies its server
        # (qore#9124)
        su = new SignedUrlProbe({"gcp_project_id": "p", "restclient_options": {"ssl_ca_file": "/ca.pem",
            "ssl_verify_cert": False}});
        assertEq(True, su.iam().getConstructorOptions().ssl_verify_cert);
        # ... also from the TLS options of a REST client object given by the caller
        su = new SignedUrlProbe({"gcp_project_id": "p", "restclient":
            new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo({"ssl_ca_path": "/ca",
                "ssl_verify_cert": True})});
        opts = su.iam().getConstructorOptions();
        assertEq("/ca", opts.ssl_ca_path);
        assertEq(True, opts.ssl_verify_cert);
    }

    signedUrlContextTest() {
        # a credential context given by the caller: only the options of a credential exchange reach the IAM client,
        # which sends the bearer token
        hash<auto> opts;
        SSLCertificate pin(TestCertificates::CertPem);
        SignedUrlProbe su;
        su = new SignedUrlProbe(new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo({}),
            <GcsAuthContext>{"project_id": "p", "tls_trust": {"ssl_ca_file": "/ca.pem", "ssl_verify_cert": False,
                "accept_all_certs": True, "ssl_pinned_cert": pin, "ssl_cert_path": "/nonexistent/client.pem",
                "ssl_key_path": "/nonexistent/client.key"}});
        opts = su.iam().getConstructorOptions();
        assertEq("/ca.pem", opts.ssl_ca_file);
        # the pin of the context turns verification on (qore#8723)
        assertEq(True, opts.ssl_verify_cert, "the pin turns verification on");
        foreach string key in (("accept_all_certs", "ssl_pinned_cert", "ssl_cert_path", "ssl_key_path")) {
            assertFalse(opts.hasKey(key), key);
        }
    }

    signedUrlCombinedTest() {
        # the (rest, auth) constructor: the client's verify-on setting is taken also with a credential context; the
        # trust options are those of the context when it gives any, else those of the client (never combined)
        GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo rest({"ssl_ca_path": "/client-ca",
            "ssl_verify_cert": True});
        SignedUrlProbe su(rest, <GcsAuthContext>{"project_id": "p", "tls_trust": {"ssl_ca_file": "/context-ca.pem"}});
        hash<auto> opts = su.iam().getConstructorOptions();
        assertEq("/context-ca.pem", opts.ssl_ca_file);
        assertFalse(opts.hasKey("ssl_ca_path"), "the trust options of the context, as a whole");
        assertEq(True, opts.ssl_verify_cert, "the client's verify-on setting");
        assertEq({"ssl_ca_file": "/context-ca.pem", "ssl_verify_cert": True}, su.getAuthContext().tls_trust);
        # without trust options in the context, those of the client; an empty trust option gives no trust
        su = new SignedUrlProbe(rest, <GcsAuthContext>{"project_id": "p", "tls_trust": {"ssl_verify_cert": False,
            "ssl_ca_file": ""}});
        assertEq({"ssl_ca_path": "/client-ca", "ssl_verify_cert": True}, su.getAuthContext().tls_trust);
        opts = su.iam().getConstructorOptions();
        assertEq("/client-ca", opts.ssl_ca_path);
        assertEq(True, opts.ssl_verify_cert);
        # the context's verify-on setting is taken with a client that has none
        su = new SignedUrlProbe(new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo({}),
            <GcsAuthContext>{"project_id": "p", "tls_trust": {"ssl_verify_cert": True}});
        assertEq({"ssl_verify_cert": True}, su.getAuthContext().tls_trust);
    }

    borrowerTest() {
        # the providers take the credential options of a client that the host lends a sandboxed borrower; lending the
        # client authorizes the borrower to its constructor options as well
        Program p(PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(False);
        p.setSandboxManager(sm);
        p.parse(BorrowerCode, "borrower");
        GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo gcs({"ssl_ca_file": "/ca.pem",
            "ssl_verify_cert": True, "token": "HOST-SECRET"});
        RestClientIo::RestClientIo vx({"url": "https://us-central1-aiplatform.googleapis.com", "no_connect": True,
            "ssl_ca_file": "/ca.pem", "ssl_verify_cert": True, "token": "HOST-SECRET"});
        # the providers read the options whether their modules are library code or act as the code of the borrower
        assertEq("done", p.callFunction("gcs", gcs), "Cloud Storage provider");
        assertEq("done", p.callFunction("vertex", vx), "Vertex AI provider");
        # the borrower takes the options of the lent client
        hash<auto> opts = p.callFunction("gcsOptions", gcs);
        assertEq("HOST-SECRET", opts.token, "the token in the options of the lent client");
        assertEq("/ca.pem", opts.ssl_ca_file, "the trust options of the lent client");
        assertEq(True, opts.ssl_verify_cert, "the verify-on setting of the lent client");
    }

    gcsVertexTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        # each case gets a token from the untrusted token endpoint: with a setting that turns verification on, the
        # exchange is refused, and without it, the Tolerant mode accepts the endpoint
        list<hash<auto>> cases = (
            {"name": "GoogleCloudStorageRestConnection", "run": string sub (bool verify) {
                hash<auto!> opts = {"gcp_project_id": "p", "gcp_sa_json_path": sa_file};
                if (verify) {
                    opts.ssl_verify_cert = True;
                }
                return new GoogleCloudStorageRestClient::GoogleCloudStorageRestConnection("gcs", "test",
                    "gcs://storage.googleapis.com", {}, opts).getAccessToken();
            }},
            {"name": "GoogleCloudStorageDataProvider (restclient_options)", "run": string sub (bool verify) {
                return (new GcsProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file,
                    "restclient_options": verify ? {"ssl_verify_cert": True} : {}})).token();
            }},
            {"name": "GoogleCloudStorageDataProvider (restclient)", "run": string sub (bool verify) {
                return (new GcsProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file, "restclient":
                    new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo(verify
                        ? {"ssl_verify_cert": True} : {})})).token();
            }},
            {"name": "VertexAiDataProvider (restclient)", "run": string sub (bool verify) {
                hash<auto!> rco = {"url": trusted.url};
                if (verify) {
                    rco.ssl_verify_cert = True;
                }
                return (new VertexDpProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file,
                    "restclient": new RestClientIo::RestClientIo(rco)})).authHeader().Authorization;
            }},
        );
        foreach hash<auto> c in (cases) {
            foreach bool verify in ((False, True)) {
                GcpAuth::clearTokenCache();
                int before = unknown.getHits();
                *string tok;
                *hash<ExceptionInfo> err;
                try {
                    tok = c.run(verify);
                } catch (hash<ExceptionInfo> ex) {
                    err = ex;
                }
                string label = sprintf("%s, Tolerant, ssl_verify_cert %y", c.name, verify);
                if (verify) {
                    assertEq(before, unknown.getHits(), label + ": the token endpoint is refused");
                    assertRegex("^GCP-AUTH-ERROR", err ? tls_error_text(err) : "no error", label);
                } else {
                    assertEq(before + 1, unknown.getHits(), label + ": the token endpoint is accepted");
                    assertRegex("tok$", tok ?? (err ? tls_error_text(err) : ""), label);
                }
            }
        }
    }

    gcsPinTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        # a pin, of the client's options or of its shared connection manager, turns the verification of the token
        # exchange on also under the Tolerant mode: the untrusted token endpoint is refused (qore#8723)
        HttpClientIo::HttpClientConnectionManager mgr(<HttpClientIo::HttpClientConnectionManagerOptions>{
            "ssl_pinned_cert": pki.localhost_cert,
        });
        on_exit mgr.closeAll();
        list<hash<auto>> cases = (
            {"name": "GoogleCloudStorageDataProvider (restclient_options with a pin)", "run": string sub () {
                return (new GcsProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file,
                    "restclient_options": {"ssl_pinned_cert": pki.localhost_cert}})).token();
            }},
            {"name": "GoogleCloudStorageDataProvider (restclient on a pinned shared manager)", "run": string sub () {
                return (new GcsProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file, "restclient":
                    new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo({}, mgr)})).token();
            }},
            {"name": "VertexAiDataProvider (restclient on a pinned shared manager)", "run": string sub () {
                return (new VertexDpProbe({"gcp_project_id": "p", "gcp_sa_json_path": sa_file,
                    "restclient": new RestClientIo::RestClientIo({"url": trusted.url}, mgr)})).authHeader()
                    .Authorization;
            }},
            {"name": "GoogleCloudStorageRestConnection (pin)", "run": string sub () {
                return new GoogleCloudStorageRestClient::GoogleCloudStorageRestConnection("gcs", "test",
                    "gcs://storage.googleapis.com", {}, {"gcp_project_id": "p", "gcp_sa_json_path": sa_file,
                    "ssl_pinned_cert": pki.localhost_cert}).getAccessToken();
            }},
        );
        foreach hash<auto> c in (cases) {
            GcpAuth::clearTokenCache();
            int before = unknown.getHits();
            *hash<ExceptionInfo> err;
            try {
                c.run();
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
            assertEq(before, unknown.getHits(), c.name + ": the token endpoint is refused");
            assertRegex("^GCP-AUTH-ERROR", err ? tls_error_text(err) : "no error", c.name);
        }
        # the IAM client of the signed-URL provider of a client on a pinned shared manager is verified too
        SignedUrlProbe su({"gcp_project_id": "p", "restclient":
            new GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo({}, mgr)});
        assertEq(True, su.iam().getConstructorOptions().ssl_verify_cert, "the IAM client of a pinned client");
    }

    documentAiTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        # with a forced JIT mode, the code of the client and of the server is compiled in the first request, which is no
        # part of what the test checks: this request has a limit of its own
        {
            int before = trusted.getHits();
            DocumentAiProbe dp({"gcp_project_id": "p", "url": trusted.url, "gcp_sa_json_path": sa_file,
                "restclient_options": {"protocol": "h2", "timeout": 600000, "connect_timeout": 600000}});
            assertThrows("REST-RESPONSE-ERROR", sub () {
                dp.client().restPost("/v1/projects/p/locations/us/processors/x:process", {});
            });
            assertEq(before + 1, trusted.getHits(), "the first request");
        }
        # given CA certificates imply the verification, also of the token endpoint, which is another origin than the
        # service: an opt-out does not apply to it; without TLS client options, the Tolerant mode applies
        foreach hash<auto> tls in ({}, {"ssl_ca_file": pki.ca_file},
                {"ssl_ca_file": pki.ca_file, "ssl_verify_cert": False},
                {"ssl_ca_file": pki.ca_file, "ssl_verify_cert": True}) {
            GcpAuth::clearTokenCache();
            hash<auto> rco = {"protocol": "h2"} + tls;
            int token_before = unknown.getHits();
            int service_before = trusted.getHits();
            *hash<ExceptionInfo> err;
            try {
                DocumentAiProbe dp({"gcp_project_id": "p", "url": trusted.url, "gcp_sa_json_path": sa_file,
                    "restclient_options": rco});
                dp.client().restPost("/v1/projects/p/locations/us/processors/x:process", {});
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
            string label = sprintf("Document AI, Tolerant, %y", keys tls);
            if (tls) {
                # the untrusted token endpoint is refused, so the credential is not sent and no service request
                # is made
                assertEq(token_before, unknown.getHits(), label + ": the token endpoint is refused");
                assertEq(service_before, trusted.getHits(), label + ": no service request");
                assertRegex("^GCP-AUTH-ERROR", err ? tls_error_text(err) : "", label);
            } else {
                # the Tolerant mode accepts the untrusted token endpoint
                assertEq(token_before + 1, unknown.getHits(), label + ": the token endpoint is accepted");
                assertEq(service_before + 1, trusted.getHits(), label + ": the service request is made");
            }
        }
    }
    #! Returns the credential endpoint fetchers: each gets a credential from the endpoint at the base URL with the
    #! TLS options of a client and returns it
    private list<hash<auto>> credentialFetchers() {
        return (
            {"name": "AWS IMDSv2", "err": "AWSRESTCLIENT-IMDS-ERROR", "expect": "ASIA-ENDPOINT", "no_scheme": True,
                "run": string sub (string url, *hash<auto> tls) {
                    return AwsRestClient::AwsRestClientBase::getImdsCredentials({"aws_imds_url": url,
                        "aws_imds_timeout": 30000} + tls).aws_keyid;
                }},
            {"name": "AWS ECS", "err": "AWSRESTCLIENT-IMDS-ERROR", "expect": "ASIA-ENDPOINT",
                "run": string sub (string url, *hash<auto> tls) {
                    setenv("AWS_CONTAINER_CREDENTIALS_FULL_URI", url + "/ecs-credentials");
                    on_exit unsetenv("AWS_CONTAINER_CREDENTIALS_FULL_URI");
                    return AwsRestClient::AwsRestClientBase::getEcsCredentials(tls).aws_keyid;
                }},
            {"name": "GCP metadata server", "err": "GCP-AUTH-ERROR", "expect": "endpoint-tok", "no_scheme": True,
                "run": string sub (string url, *hash<auto> tls) {
                    return GcpAuth::getAccessTokenFromMetadataServer(("https://www.googleapis.com/auth/cloud-platform",),
                        {"metadata_endpoint": url, "force_refresh": True}, tls);
                }},
            {"name": "GCP ADC chain (metadata server)", "err": "GCP-AUTH-ERROR", "expect": "endpoint-tok",
                "no_scheme": True,
                "run": string sub (string url, *hash<auto> tls) {
                    return GcpAuth::getAccessToken(NOTHING, ("https://www.googleapis.com/auth/cloud-platform",),
                        {"metadata_endpoint": url, "force_refresh": True}, tls);
                }},
            {"name": "Azure managed identity", "err": "AZURE-AUTH-ERROR", "expect": "endpoint-tok", "no_scheme": True,
                "run": string sub (string url, *hash<auto> tls) {
                    return AzureAuth::getEntraTokenManagedIdentity("https://cognitiveservices.azure.com", NOTHING,
                        {"imds_endpoint": url, "force_refresh": True}, tls);
                }},
        );
    }

    #! Gets a credential from an endpoint and checks whether the request reached it
    private checkCredentialEndpoint(hash<auto> f, CredentialEndpoint ep, *hash<auto> tls, bool accepted,
            string label, *string url) {
        int before = ep.getHits();
        *string rv;
        *hash<ExceptionInfo> err;
        try {
            rv = f.run(url ?? ep.url, tls);
        } catch (hash<ExceptionInfo> ex) {
            err = ex;
        }
        label = sprintf("%s: %s", f.name, label);
        if (accepted) {
            assertEq(f.expect, rv ?? (err ? tls_error_text(err) : ""), label);
            assertGt(before, ep.getHits(), label + ": the endpoint is reached");
        } else {
            assertEq(before, ep.getHits(), label + ": no request reaches the endpoint");
            assertRegex("^" + f.err, err ? tls_error_text(err) : "no error", label);
        }
    }

    credentialEndpointTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        on_exit set_global_tls_verify_mode(mode);
        string pin = pki.localhost_cert;
        foreach hash<auto> f in (credentialFetchers()) {
            # under the Tolerant mode, a pinned client or one with a setting that turns verification on verifies an
            # https credential endpoint: the endpoint of an unknown issuer is refused before the credential request
            # is sent (qore#9007)
            set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_cert": True}, False, "Tolerant, ssl_verify_cert");
            checkCredentialEndpoint(f, cred_unknown, {"ssl_pinned_cert": pin}, False, "Tolerant, pin");
            # the pin is never given to the credential endpoint, and its opt-out does not apply there
            checkCredentialEndpoint(f, cred_unknown, {"ssl_pinned_cert": pin, "ssl_verify_cert": False}, False,
                "Tolerant, pin with an opt-out");
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_mode": SSL_VERIFY_PEER}, False,
                "Tolerant, ssl_verify_mode");
            # a client without a verification setting or a pin follows the process-wide mode, which accepts the
            # endpoint under Tolerant
            checkCredentialEndpoint(f, cred_unknown, NOTHING, True, "Tolerant, no TLS options");
            # an opt-out applies only to the client's own origin: the endpoint is verified (qore#9124)
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_cert": False}, False, "Tolerant, opt-out");
            # the trust options of the client are used: the endpoint of the test CA is accepted with them
            checkCredentialEndpoint(f, cred_trusted, {"ssl_ca_file": pki.ca_file, "ssl_pinned_cert": pin}, True,
                "Tolerant, pin and the trust of the test CA");
            # ... and refused without them
            checkCredentialEndpoint(f, cred_trusted, {"ssl_pinned_cert": pin}, False,
                "Tolerant, pin without the trust of the test CA");

            # under the Strict mode, every client verifies the endpoint, and the opt-out of the client does not apply
            set_global_tls_verify_mode(TlsVerifyMode::Strict);
            checkCredentialEndpoint(f, cred_unknown, NOTHING, False, "Strict, no TLS options");
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_cert": False}, False, "Strict, opt-out");
            checkCredentialEndpoint(f, cred_trusted, {"ssl_ca_file": pki.ca_file}, True,
                "Strict, the trust of the test CA");
        }
    }

    awsCredentialEndpointClientTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        HttpClientIo::HttpClientConnectionManager mgr(<HttpClientIo::HttpClientConnectionManagerOptions>{
            "ssl_pinned_cert": pki.localhost_cert,
        });
        on_exit mgr.closeAll();
        hash<auto> opts = {"url": trusted.url, "aws_region": "us-east-1", "aws_service": "iam",
            "aws_imds_url": cred_unknown.url, "aws_imds_timeout": 30000};
        # with a forced JIT mode, the code of the clients and of the endpoint is compiled in the first credential
        # requests, which is no part of what the test checks: these requests have a limit of their own
        {
            AwsRestClient::AwsRestClientIo first_io(opts + {"aws_imds_timeout": 600000});
            AwsRestClient::AwsRestClient first_sync(opts + {"aws_imds_timeout": 600000}, True);
        }
        # the clients of a pinned client, or of one on a pinned shared manager, refuse the https IMDS endpoint of an
        # unknown issuer: no credential request reaches it, and the client has no credentials
        list<hash<auto>> refused = (
            {"name": "AwsRestClient (pin)", "run": sub () {
                new AwsRestClient::AwsRestClient(opts + {"ssl_pinned_cert": pki.localhost_cert}, True);
            }},
            {"name": "AwsRestClient (ssl_verify_cert)", "run": sub () {
                new AwsRestClient::AwsRestClient(opts + {"ssl_verify_cert": True}, True);
            }},
            {"name": "AwsRestClientIo (pin)", "run": sub () {
                new AwsRestClient::AwsRestClientIo(opts + {"ssl_pinned_cert": pki.localhost_cert});
            }},
            {"name": "AwsRestClientIo (pinned shared manager)", "run": sub () {
                new AwsRestClient::AwsRestClientIo(opts, mgr);
            }},
        );
        foreach hash<auto> c in (refused) {
            foreach bool ecs in ((False, True)) {
                string label = sprintf("%s, %s", c.name, ecs ? "ECS and IMDS" : "IMDS");
                if (ecs) {
                    setenv("AWS_CONTAINER_CREDENTIALS_FULL_URI", cred_unknown.url + "/ecs-credentials");
                }
                on_exit unsetenv("AWS_CONTAINER_CREDENTIALS_FULL_URI");
                int before = cred_unknown.getHits();
                assertThrows("AWSRESTCLIENT-ERROR", "aws_keyid", c.run, NOTHING, label);
                assertEq(before, cred_unknown.getHits(), label + ": no request reaches the endpoint");
            }
        }
        # a client without a pin or a setting that turns verification on follows the process-wide mode
        int before = cred_unknown.getHits();
        AwsRestClient::AwsRestClientIo io(opts);
        assertGt(before, cred_unknown.getHits(), "AwsRestClientIo, Tolerant: the IMDS endpoint is reached");
        before = cred_unknown.getHits();
        AwsRestClient::AwsRestClient sync(opts, True);
        assertGt(before, cred_unknown.getHits(), "AwsRestClient, Tolerant: the IMDS endpoint is reached");
        # with the trust options of the test CA, a pinned client gets the credentials of an https endpoint of the test
        # CA
        before = cred_trusted.getHits();
        io = new AwsRestClient::AwsRestClientIo(opts + {"aws_imds_url": cred_trusted.url,
            "ssl_ca_file": pki.ca_file}, mgr);
        assertGt(before, cred_trusted.getHits(), "AwsRestClientIo (pinned shared manager, trust): the IMDS endpoint");
    }

    plainCredentialEndpointTest() {
        if (!cred_plain) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        on_exit set_global_tls_verify_mode(mode);
        # a plain HTTP credential endpoint (the default link-local endpoints) takes no TLS options, also of a pinned
        # client with trust options that do not exist, in every process-wide mode
        SSLCertificate pin(TestCertificates::CertPem);
        hash<auto> tls = {"ssl_pinned_cert": pin, "ssl_verify_cert": True, "ssl_ca_file": "/nonexistent/ca.pem"};
        foreach TlsVerifyMode m in ((TlsVerifyMode::Strict, TlsVerifyMode::Tolerant)) {
            set_global_tls_verify_mode(m);
            foreach hash<auto> f in (credentialFetchers()) {
                checkCredentialEndpoint(f, cred_plain, tls, True, sprintf("plain HTTP, %s, pinned", m));
                checkCredentialEndpoint(f, cred_plain, NOTHING, True, sprintf("plain HTTP, %s", m));
            }
        }
        # the AWS clients of a pinned client get the credentials of a plain HTTP IMDS endpoint
        hash<auto> opts = {"url": "https://localhost:1", "aws_region": "us-east-1", "aws_service": "iam",
            "aws_imds_url": cred_plain.url, "aws_imds_timeout": 30000, "ssl_pinned_cert": pin};
        int before = cred_plain.getHits();
        AwsRestClient::AwsRestClientIo io(opts);
        AwsRestClient::AwsRestClient sync(opts, True);
        assertEq(before + 6, cred_plain.getHits(), "the AWS clients reach the plain HTTP IMDS endpoint");
    }
    noSchemeCredentialEndpointTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        on_exit set_global_tls_verify_mode(mode);
        # the HTTP client reaches a URL without a scheme over https, so the credential endpoint takes the TLS options
        # of an https endpoint (qore#9007); the ECS endpoint, whose URL is completed with http, is not given one
        string url = cred_unknown.url;
        url =~ s/^https:\/\///;
        string trusted_url = cred_trusted.url;
        trusted_url =~ s/^https:\/\///;
        string pin = pki.localhost_cert;
        foreach hash<auto> f in (credentialFetchers()) {
            if (!f.no_scheme) {
                continue;
            }
            set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_cert": True}, False,
                "no scheme, Tolerant, ssl_verify_cert", url);
            checkCredentialEndpoint(f, cred_unknown, {"ssl_pinned_cert": pin}, False, "no scheme, Tolerant, pin", url);
            checkCredentialEndpoint(f, cred_unknown, NOTHING, True, "no scheme, Tolerant, no TLS options", url);
            checkCredentialEndpoint(f, cred_trusted, {"ssl_ca_file": pki.ca_file, "ssl_pinned_cert": pin}, True,
                "no scheme, Tolerant, pin and the trust of the test CA", trusted_url);
            set_global_tls_verify_mode(TlsVerifyMode::Strict);
            checkCredentialEndpoint(f, cred_unknown, NOTHING, False, "no scheme, Strict, no TLS options", url);
        }
        # the AWS clients of a pinned client, also of one on a pinned shared manager, refuse an IMDS endpoint without a
        # scheme of an unknown issuer under the Tolerant mode
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        HttpClientIo::HttpClientConnectionManager mgr(<HttpClientIo::HttpClientConnectionManagerOptions>{
            "ssl_pinned_cert": pin,
        });
        on_exit mgr.closeAll();
        hash<auto> opts = {"url": trusted.url, "aws_region": "us-east-1", "aws_service": "iam", "aws_imds_url": url,
            "aws_imds_timeout": 30000};
        int before = cred_unknown.getHits();
        assertThrows("AWSRESTCLIENT-ERROR", "aws_keyid", sub () {
            new AwsRestClient::AwsRestClientIo(opts + {"ssl_pinned_cert": pin});
        }, NOTHING, "AwsRestClientIo (pin), no scheme");
        assertThrows("AWSRESTCLIENT-ERROR", "aws_keyid", sub () {
            new AwsRestClient::AwsRestClientIo(opts, mgr);
        }, NOTHING, "AwsRestClientIo (pinned shared manager), no scheme");
        assertThrows("AWSRESTCLIENT-ERROR", "aws_keyid", sub () {
            new AwsRestClient::AwsRestClient(opts + {"ssl_pinned_cert": pin}, True);
        }, NOTHING, "AwsRestClient (pin), no scheme");
        assertEq(before, cred_unknown.getHits(), "the AWS clients, no scheme: no request reaches the endpoint");
    }

    redirectCredentialEndpointTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        # the credential endpoints do not follow a redirect: an https endpoint that redirects to plain HTTP does not
        # move the credential request (and the IMDSv2 session token) to the plain HTTP endpoint (qore#9007)
        foreach hash<auto> f in (credentialFetchers()) {
            int plain_before = cred_plain.getHits();
            int before = cred_redirect.getHits();
            *string rv;
            *hash<ExceptionInfo> err;
            try {
                rv = f.run(cred_redirect.url, NOTHING);
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
            assertEq(before + 1, cred_redirect.getHits(), f.name + ": the redirecting endpoint is reached");
            assertEq(plain_before, cred_plain.getHits(), f.name + ": the redirect is not followed");
            assertRegex("^" + f.err, err ? tls_error_text(err) : sprintf("no error: %y", rv), f.name);
        }
    }

    #! Writes a credential file of the given type whose token endpoint is at the base URL and returns its path
    private string credentialFile(string type, string url) {
        hash<auto> cred = type == "service_account"
            ? {"client_email": "sa@example.invalid", "private_key": pki.rsa_key}
            : {"client_id": "c", "client_secret": "s", "refresh_token": "r"};
        string path = sprintf("%s/cred-%d.json", tmp.path, ++cred_files);
        File f();
        f.open2(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
        f.write(make_json({"type": type, "token_uri": url + "/token"} + cred));
        f.close();
        return path;
    }

    #! Returns the cached token exchanges of GcpAuth and AzureAuth: each gets a token from the endpoint at the base
    #! URL with the TLS options of a client, from the cache if it has one for the request, and returns it
    private list<hash<auto>> tokenExchanges() {
        list<string> scopes = ("https://www.googleapis.com/auth/cloud-platform",);
        return (
            {"name": "GCP metadata server", "err": "GCP-AUTH-ERROR", "expect": "endpoint-tok",
                "run": string sub (string url, *hash<auto> tls) {
                    return GcpAuth::getAccessTokenFromMetadataServer(scopes, {"metadata_endpoint": url}, tls);
                }},
            {"name": "GCP service account", "err": "GCP-AUTH-ERROR", "expect": "endpoint-tok",
                "run": string sub (string url, *hash<auto> tls) {
                    return GcpAuth::getAccessTokenFromServiceAccountFile(credentialFile("service_account", url),
                        scopes, NOTHING, tls);
                }},
            {"name": "GCP authorized user", "err": "GCP-AUTH-ERROR", "expect": "endpoint-tok",
                "run": string sub (string url, *hash<auto> tls) {
                    return GcpAuth::getAccessTokenFromAuthorizedUserFile(credentialFile("authorized_user", url),
                        NOTHING, tls);
                }},
            {"name": "Azure managed identity", "err": "AZURE-AUTH-ERROR", "expect": "endpoint-tok",
                "run": string sub (string url, *hash<auto> tls) {
                    return AzureAuth::getEntraTokenManagedIdentity("https://cognitiveservices.azure.com", NOTHING,
                        {"imds_endpoint": url}, tls);
                }},
            {"name": "Azure client credentials", "err": "AZURE-AUTH-ERROR", "expect": "endpoint-tok",
                "run": string sub (string url, *hash<auto> tls) {
                    return AzureAuth::getEntraTokenClientCredentials("t", "c", "s",
                        "https://cognitiveservices.azure.com/.default", {"base_url": url}, tls);
                }},
        );
    }

    redirectTokenExchangeTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
        on_exit set_global_tls_verify_mode(mode);
        # a credential or token exchange does not follow a redirect: a 307 of the endpoint would repeat the request
        # with its credentials (a client secret, a refresh token, an assertion or a signed STS request) to the target,
        # here a plain HTTP endpoint (qore#9035)
        list<hash<auto>> exchanges = tokenExchanges() + ({"name": "AWS STS AssumeRole",
            "err": "AWSRESTCLIENT-STS-ERROR", "run": string sub (string url, *hash<auto> tls) {
                return AwsRestClient::AwsRestClientBase::assumeRole({"aws_keyid": "AKIA-BASE",
                    "aws_secret": "base-secret", "aws_token": "base-session",
                    "aws_role_arn": "arn:aws:iam::123456789012:role/test", "aws_sts_endpoint": url} + tls).aws_keyid;
            }},);
        foreach hash<auto> f in (exchanges) {
            GcpAuth::clearTokenCache();
            AzureAuth::clearTokenCache();
            int plain_before = cred_plain.getHits();
            int before = cred_redirect.getHits();
            *string rv;
            *hash<ExceptionInfo> err;
            try {
                rv = f.run(cred_redirect.url, NOTHING);
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
            assertEq(before + 1, cred_redirect.getHits(), f.name + ": the redirecting endpoint is reached once");
            assertEq(plain_before, cred_plain.getHits(), f.name + ": the redirect target never gets the request");
            assertRegex("^" + f.err, err ? tls_error_text(err) : sprintf("no error: %y", rv), f.name);
        }
    }

    #! Gets a token that is served from the cache: the endpoint is not reached
    private checkCachedToken(hash<auto> f, CredentialEndpoint ep, *hash<auto> tls, string label) {
        int before = ep.getHits();
        string rv = f.run(ep.url, tls);
        label = sprintf("%s: %s", f.name, label);
        assertEq(f.expect, rv, label);
        assertEq(before, ep.getHits(), label + ": the token is served from the cache");
    }

    tokenCacheTlsTest() {
        if (!pki) {
            testSkip("no PKI");
        }
        TlsVerifyMode mode = get_global_tls_verify_mode();
        on_exit set_global_tls_verify_mode(mode);
        string pin = pki.localhost_cert;
        hash<auto> test_ca = {"ssl_ca_file": pki.ca_file, "ssl_verify_cert": True};
        hash<auto> ca_store = {"ssl_trust_store": new SSLTrustStore(new SSLCertificate(
            ReadOnlyFile::readTextFile(pki.ca_file))), "ssl_verify_cert": True};
        hash<auto> other_store = {"ssl_trust_store": new SSLTrustStore(new SSLCertificate(TestCertificates::CertPem)),
            "ssl_verify_cert": True};
        # a token is cached for the TLS settings of its request: one fetched without verification is never served to
        # a request that verifies, and one verified with the trust of one CA is never served to a request that trusts
        # other certificates; such a request reaches the endpoint, which fails its verification (qore#9028)
        foreach hash<auto> f in (tokenExchanges()) {
            GcpAuth::clearTokenCache();
            AzureAuth::clearTokenCache();
            set_global_tls_verify_mode(TlsVerifyMode::Tolerant);
            checkCredentialEndpoint(f, cred_unknown, NOTHING, True, "Tolerant, a fetch without verification");
            checkCachedToken(f, cred_unknown, NOTHING, "Tolerant, the same request");
            checkCredentialEndpoint(f, cred_unknown, {"ssl_verify_cert": True}, False,
                "Tolerant, ssl_verify_cert after a fetch without verification");
            checkCredentialEndpoint(f, cred_unknown, {"ssl_pinned_cert": pin}, False,
                "Tolerant, pin after a fetch without verification");
            set_global_tls_verify_mode(TlsVerifyMode::Strict);
            checkCredentialEndpoint(f, cred_unknown, NOTHING, False, "Strict after a fetch without verification");
            checkCredentialEndpoint(f, cred_trusted, test_ca, True, "Strict, verified with the test CA");
            checkCachedToken(f, cred_trusted, test_ca, "Strict, verified with the test CA again");
            checkCredentialEndpoint(f, cred_trusted, {"ssl_verify_cert": True}, False,
                "Strict, verified with the default CAs after a fetch verified with the test CA");
            # a trust store is keyed by its certificates: a token verified with a store of the test CA is not served
            # to a request with a store of other certificates
            checkCredentialEndpoint(f, cred_trusted, ca_store, True, "Strict, verified with a store of the test CA");
            checkCachedToken(f, cred_trusted, ca_store, "Strict, verified with a store of the test CA again");
            checkCredentialEndpoint(f, cred_trusted, other_store, False,
                "Strict, verified with a store of other certificates after a fetch verified with the test CA's store");
        }
    }
}
