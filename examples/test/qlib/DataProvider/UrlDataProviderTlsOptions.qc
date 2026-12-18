# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

/*  The data providers configured by a URL (or a region) and an API key created their REST clients from those options
    only, so that a private CA, a trust store, a pinned certificate, a verification mode or a client certificate could
    not be given (qore#9130).  They now take the TLS client options of their tls_options constructor option, checked
    with http_client_tls_client_options(), for every client that they create: the Unstructured Platform API client and
    the Bedrock control-plane client take them for the origin of the provider's URL only.
*/

%modern

class OkHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        return makeResponse(200, make_json({"ok": True}), {"Content-Type": MimeTypeJson});
    }
}

# each data provider exposes the REST client that it created

class TestChroma inherits ChromaDataProvider {
    constructor(*hash<auto> o) : ChromaDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestExa inherits ExaDataProvider {
    constructor(*hash<auto> o) : ExaDataProvider(o) {}
    RestClientIo::RestClientIo client() { return cast<RestClientIo::RestClientIo>(rest); }
}

# the base class of the Exa data providers built with options, which no data provider of the module derives from yet
class TestExaCommon inherits ExaDataProviderCommon {
    constructor(*hash<auto> o) : ExaDataProviderCommon(o) {}
    string getName() { return "test"; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return <DataProviderInfo>{"name": "test"}; }
    RestClientIo::RestClientIo client() { return rest; }
}

class TestLlamaParse inherits LlamaParseDataProvider {
    constructor(*hash<auto> o) : LlamaParseDataProvider(o) {}
    RestClientIo::RestClientIo client() { return cast<RestClientIo::RestClientIo>(rest); }
}

class TestLlamaParseDocument inherits LlamaParseDocumentDataProvider {
    constructor(*hash<auto> o) : LlamaParseDocumentDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestMilvus inherits MilvusDataProvider {
    constructor(*hash<auto> o) : MilvusDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestWeaviate inherits WeaviateDataProvider {
    constructor(*hash<auto> o) : WeaviateDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestPinecone inherits PineconeDataProvider {
    constructor(*hash<auto> o) : PineconeDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestUnstructured inherits UnstructuredDataProvider {
    constructor(*hash<auto> o) : UnstructuredDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestAwsTextract inherits AwsTextractDataProvider {
    constructor(*hash<auto> o) : AwsTextractDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

class TestAzureDocumentIntelligence inherits AzureDocumentIntelligenceDataProvider {
    constructor(*hash<auto> o) : AzureDocumentIntelligenceDataProvider(o) {}
    RestClientIo::RestClientIo client() { return rest; }
}

public class UrlDataProviderTlsOptionsBase inherits QUnit::Test {
    private {
        *TlsClientOptionsServer s;
        int part;
        #! the AWS credentials of the AWS clients: not real ones; the local server does not check the signatures
        const AwsCreds = {"aws_keyid": "AKIDTEST9130", "aws_secret": "not-a-real-secret-9130"};
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "Chroma", \chroma());
        addPartCase(1, "Exa", \exa());
        addPartCase(1, "LlamaParse", \llamaParse());
        addPartCase(1, "Milvus", \milvus());
        addPartCase(1, "Weaviate", \weaviate());
        addPartCase(1, "Pinecone", \pinecone());
        addPartCase(2, "Unstructured", \unstructured());
        addPartCase(2, "Unstructured Platform API", \unstructuredPlatform());
        addPartCase(2, "Vertex AI", \vertexAi());
        addPartCase(2, "AWS Textract", \awsTextract());
        addPartCase(2, "Azure Document Intelligence", \azureDocumentIntelligence());
        addPartCase(2, "Bedrock", \bedrock());
        addPartCase(2, "Bedrock control plane", \bedrockControl());
        addPartCase(2, "option value types", \valueTypes());
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        if (!TlsClientOptionsServer::unavailable()) {
            s = new TlsClientOptionsServer(new OkHandler(), MimeTypeJson);
        }
    }

    globalTearDown() {
        delete s;
    }

    private checkPki() {
        if (*string why = TlsClientOptionsServer::unavailable()) {
            testSkip(why);
        }
    }

    #! Makes a request with the client
    static request(RestClientIo::RestClientIo client, string path = "/v1/test") {
        hash<auto> body = client.restGet(path).body;
        if (body.ok !== True) {
            throw "TEST-ERROR", sprintf("unexpected response: %y", body);
        }
    }

    #! Runs the matrix with the client that a call creates
    private matrix(string label, code make, string path = "/v1/test") {
        TlsClientOptionsMatrix m(self, s, label, sub (string url, hash<auto> opts) {
            UrlDataProviderTlsOptionsBase::request(make(url, opts), path);
        });
        m.invalid_err = "HTTPCLIENT-OPTION-ERROR";
        m.verify_mode = True;
        m.run();
    }

    #! A client of a fixed URL (of a region) is checked with a client of the local server with its TLS options
    static RestClientIo::RestClientIo localClient(RestClientIo::RestClientIo rest, string url) {
        hash<auto> opts = rest.getConstructorOptions(){HttpClientIo::HttpClientTlsOptions};
        return new RestClientIo::RestClientIo({"url": url} + opts);
    }

    chroma() {
        checkPki();
        matrix("ChromaDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestChroma({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    exa() {
        checkPki();
        matrix("ExaDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestExa({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
        matrix("ExaDataProviderCommon", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestExaCommon({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    llamaParse() {
        checkPki();
        matrix("LlamaParseDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestLlamaParse({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
        matrix("LlamaParseDocumentDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestLlamaParseDocument({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    milvus() {
        checkPki();
        matrix("MilvusDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestMilvus({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    weaviate() {
        checkPki();
        matrix("WeaviateDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestWeaviate({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    pinecone() {
        checkPki();
        matrix("PineconeDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestPinecone({"url": url, "apikey": "test-key", "tls_options": opts}).client();
        });
    }

    unstructured() {
        checkPki();
        matrix("UnstructuredDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestUnstructured({"url": url, "apikey": "test-key", "platform_url": url,
                "tls_options": opts}).client();
        });
    }

    #! The Platform API client takes the TLS options for a Platform API URL of the partition API's origin, and the
    #! trust options only for another origin, whose server it verifies
    unstructuredPlatform() {
        checkPki();
        matrix("Unstructured Platform API client", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            return new TestUnstructured({"url": url, "apikey": "test-key", "platform_url": url + "/platform",
                "tls_options": opts}).getPlatformClient();
        });
        string other = s.getOtherUrl();
        code platform = RestClientIo::RestClientIo sub (hash<auto> opts) {
            return new TestUnstructured({"url": s.url, "apikey": "test-key", "platform_url": other,
                "tls_options": opts}).getPlatformClient();
        };
        # the trust options apply to another origin
        UrlDataProviderTlsOptionsBase::request(platform({"ssl_ca_file": s.pki.ca_file}));
        # the verification opt-out, the pin and the client certificate do not
        otherOriginRefused("Unstructured Platform API: opt-out", platform({"ssl_verify_cert": False}));
        otherOriginRefused("Unstructured Platform API: SSL_VERIFY_NONE",
            platform({"ssl_verify_mode": SSL_VERIFY_NONE}));
        otherOriginRefused("Unstructured Platform API: pin", platform({"ssl_pinned_cert": s.pki.localhost_cert}));
        # a pin of another certificate is not checked at another origin
        UrlDataProviderTlsOptionsBase::request(platform({"ssl_ca_file": s.pki.ca_file,
            "ssl_pinned_cert": s.pki.other_cert}));
        # the client certificate is presented to a Platform API of the partition API's origin, and not to one of
        # another origin, which refuses a connection without it
        hash<auto> mtls = {"ssl_ca_file": s.pki.ca_file, "ssl_cert_path": s.client_cert_file,
            "ssl_key_path": s.client_key_file};
        UrlDataProviderTlsOptionsBase::request(new TestUnstructured({"url": s.mtls_url, "apikey": "test-key",
            "platform_url": s.mtls_url, "tls_options": mtls}).getPlatformClient());
        otherOriginRefused("Unstructured Platform API: client certificate",
            new TestUnstructured({"url": s.url, "apikey": "test-key", "platform_url": s.mtls_url,
                "tls_options": mtls}).getPlatformClient());
    }

    vertexAi() {
        checkPki();
        matrix("VertexAiDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            VertexAiDataProvider dp({"gcp_project_id": "test-project", "tls_options": opts});
            return UrlDataProviderTlsOptionsBase::localClient(dp.getRestClient(), url);
        });
    }

    awsTextract() {
        checkPki();
        matrix("AwsTextractDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            TestAwsTextract dp({"aws_region": "us-east-1", "tls_options": opts} + AwsCreds);
            return UrlDataProviderTlsOptionsBase::localClient(dp.client(), url);
        });
    }

    azureDocumentIntelligence() {
        checkPki();
        matrix("AzureDocumentIntelligenceDataProvider", RestClientIo::RestClientIo sub (string url,
                hash<auto> opts) {
            return new TestAzureDocumentIntelligence({"url": url, "apikey": "test-key", "tls_options": opts})
                .client();
        });
    }

    bedrock() {
        checkPki();
        matrix("BedrockDataProvider", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
            BedrockDataProvider dp({"aws_region": "us-east-1", "runtime_url": url, "control_url": url,
                "tls_options": opts} + AwsCreds);
            return dp.getRestClient();
        }, "/model/test");
    }

    #! The control-plane client of another origin takes the trust options only, and verifies its server
    bedrockControl() {
        checkPki();
        string other = s.getOtherUrl();
        code router = RestClientIo::RestClientIo sub (hash<auto> opts) {
            BedrockDataProvider dp({"aws_region": "us-east-1", "runtime_url": s.url, "control_url": other,
                "tls_options": opts} + AwsCreds);
            return dp.getRestClient();
        };
        # the runtime and the control plane with the trust options
        RestClientIo::RestClientIo rc = router({"ssl_ca_file": s.pki.ca_file});
        UrlDataProviderTlsOptionsBase::request(rc, "/model/test");
        UrlDataProviderTlsOptionsBase::request(rc, "/foundation-models");
        # the verification opt-out and the pin apply to the runtime only
        foreach hash<auto> opts in ({"ssl_verify_cert": False}, {"ssl_verify_mode": SSL_VERIFY_NONE},
                {"ssl_pinned_cert": s.pki.localhost_cert}) {
            rc = router(opts);
            UrlDataProviderTlsOptionsBase::request(rc, "/model/test");
            otherOriginRefused("Bedrock control plane: " + opts.firstKey(), rc, "/foundation-models");
        }
    }

    #! Checks that a request to another origin is refused in the TLS handshake
    private otherOriginRefused(string what, RestClientIo::RestClientIo client, string path = "/v1/test") {
        bool reached = False;
        try {
            UrlDataProviderTlsOptionsBase::request(client, path);
            reached = True;
        } catch (hash<ExceptionInfo> ex) {
            assertRegex("(?i)certificate|verif|ssl|tls|handshake|alert|pinned", sprintf("%s: %s", ex.err, ex.desc),
                what + ": refused in the TLS handshake");
        }
        assertFalse(reached, what + ": accepted");
    }

    #! The tls_options option takes a hash, or no value; the other options of every type are still accepted, and TLS
    #! options of the wrong type are refused with the option's name, without the value
    valueTypes() {
        # the option is sensitive in every data provider: its values are not shown
        foreach hash<auto> i in ({
                "Chroma": ChromaDataProviderCommon::ConstructorOptions,
                "Exa": ExaDataProviderCommon::ConstructorOptions,
                "LlamaParse": LlamaParseDataProviderCommon::ConstructorOptions,
                "Milvus": MilvusDataProviderCommon::ConstructorOptions,
                "Weaviate": WeaviateDataProviderCommon::ConstructorOptions,
                "Pinecone": PineconeDataProvider::ConstructorOptions,
                "Unstructured": UnstructuredDataProviderCommon::ConstructorOptions,
                "VertexAi": VertexAiDataProviderCommon::ConstructorOptions,
                "AwsTextract": AwsTextractDataProviderCommon::ConstructorOptions,
                "AzureDocumentIntelligence": AzureDocumentIntelligenceDataProviderCommon::ConstructorOptions,
                "Bedrock": BedrockDataProviderCommon::ConstructorOptions,
            }.pairIterator()) {
            assertEq(True, i.value.tls_options.sensitive, i.key + ": tls_options is sensitive");
        }
        # a value that is not a hash is refused with the option's name, without the value, also by the root data
        # providers that build their client before the options are checked (qore#9130)
        string secret = "value-not-shown-9130";
        foreach auto v in (1, True, secret, (1, 2)) {
            foreach code make in (
                    sub () { new TestChroma({"url": "https://127.0.0.1:1", "tls_options": v}); },
                    sub () { new ExaDataProvider({"url": "https://127.0.0.1:1", "apikey": "k", "tls_options": v}); },
                    sub () { new LlamaParseDataProvider({"url": "https://127.0.0.1:1", "apikey": "k",
                        "tls_options": v}); },
                    sub () { new PineconeDataProvider({"url": "https://127.0.0.1:1", "apikey": "k",
                        "tls_options": v}); }) {
                bool reached = False;
                try {
                    make();
                    reached = True;
                } catch (hash<ExceptionInfo> ex) {
                    string msg = sprintf("%s: %s", ex.err, ex.desc);
                    assertEq("OPTION-VALUE-ERROR", ex.err, v.type());
                    assertRegex("tls_options", msg, v.type() + ": named");
                    assertFalse(msg.find(secret) >= 0, v.type() + ": the value is not shown");
                }
                assertFalse(reached, v.type() + ": accepted");
            }
        }
        foreach auto v in (NOTHING, {}, {"ssl_ca_file": NOTHING}, {"ssl_verify_cert": True}) {
            assertEq("https://127.0.0.1:1", new TestChroma({"url": "https://127.0.0.1:1", "tls_options": v})
                .client().getUrl());
            assertEq("https://127.0.0.1:2", new TestUnstructured({"url": "https://127.0.0.1:1", "apikey": "k",
                "platform_url": "https://127.0.0.1:2", "tls_options": v}).getPlatformClient().getUrl());
        }
        foreach hash<auto> tls in ({"ssl_ca_file": 1}, {"ssl_ca_file": True}, {"ssl_pinned_cert": {"x": secret}},
                {"ssl_pinned_cert": (secret,)}, {"ssl_verify_cert": secret}, {"ssl_key_password": 1}) {
            string opt = tls.firstKey();
            foreach code make in (
                    sub () { new TestChroma({"url": "https://127.0.0.1:1", "tls_options": tls}); },
                    sub () { new TestUnstructured({"url": "https://127.0.0.1:1", "apikey": "k",
                        "platformclient": NOTHING, "tls_options": tls}); },
                    sub () { new BedrockDataProvider({"aws_region": "us-east-1", "tls_options": tls} + AwsCreds); }) {
                bool reached = False;
                try {
                    make();
                    reached = True;
                } catch (hash<ExceptionInfo> ex) {
                    string msg = sprintf("%s: %s", ex.err, ex.desc);
                    assertEq("HTTPCLIENT-OPTION-ERROR", ex.err, opt);
                    assertRegex(opt, msg, opt + ": named");
                    assertFalse(msg.find(secret) >= 0, opt + ": the value is not shown");
                }
                assertFalse(reached, opt + ": accepted");
            }
        }
    }
}
