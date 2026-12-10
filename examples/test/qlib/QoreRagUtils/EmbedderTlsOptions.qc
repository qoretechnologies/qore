# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

/*  The HTTP embedders built the options of their REST clients with a helper (buildRestOptions()) from their
    configuration without any TLS client option, so that a private CA, a trust store, a pinned certificate or a
    client certificate could not be given; the Voyage embedder and reranker used a client shared by URL and key
    (qore#9124).  They now take the TLS client options of options.restclient_options, as the rerankers and vector
    stores do; a Voyage client with them is not shared.
*/

%modern

class OkHandler inherits AbstractHttpRequestHandler {
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        # the response of a Voyage rerank request, and of the other requests
        return makeResponse(200, make_json({"ok": True, "data": (), "usage": {"total_tokens": 1}}),
            {"Content-Type": MimeTypeJson});
    }
}

# each embedder exposes its cached client and a transient client (of a call with a connection timeout)

class TestBgeM3FastApiEmbedder inherits BgeM3FastApiEmbedder {
    constructor(hash<EmbedderConfig> config) : BgeM3FastApiEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestCohereEmbedder inherits CohereEmbedder {
    constructor(hash<EmbedderConfig> config) : CohereEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestFireworksEmbedder inherits FireworksEmbedder {
    constructor(hash<EmbedderConfig> config) : FireworksEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestGeminiEmbedder inherits GeminiEmbedder {
    constructor(hash<EmbedderConfig> config) : GeminiEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestJinaEmbedder inherits JinaEmbedder {
    constructor(hash<EmbedderConfig> config) : JinaEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestMistralEmbedder inherits MistralEmbedder {
    constructor(hash<EmbedderConfig> config) : MistralEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestOllamaEmbedder inherits OllamaEmbedder {
    constructor(hash<EmbedderConfig> config) : OllamaEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestOpenAiEmbedder inherits OpenAiEmbedder {
    constructor(hash<EmbedderConfig> config) : OpenAiEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestSGLangEmbedder inherits SGLangEmbedder {
    constructor(hash<EmbedderConfig> config) : SGLangEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestTogetherEmbedder inherits TogetherEmbedder {
    constructor(hash<EmbedderConfig> config) : TogetherEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

class TestVoyageEmbedder inherits VoyageEmbedder {
    constructor(hash<EmbedderConfig> config) : VoyageEmbedder(config) {}
    RestClientIo::RestClientIo cached() { return pickRestClient(); }
    RestClientIo::RestClientIo perCall() { return pickRestClient({"connect_timeout": 5s}); }
}

public class EmbedderTlsOptionsBase inherits QUnit::Test {
    private {
        *TlsClientOptionsServer s;
        hash<string, code> embedders;
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        embedders = {
            "BgeM3FastApiEmbedder": object sub (hash<EmbedderConfig> c) { return new TestBgeM3FastApiEmbedder(c); },
            "CohereEmbedder": object sub (hash<EmbedderConfig> c) { return new TestCohereEmbedder(c); },
            "FireworksEmbedder": object sub (hash<EmbedderConfig> c) { return new TestFireworksEmbedder(c); },
            "GeminiEmbedder": object sub (hash<EmbedderConfig> c) { return new TestGeminiEmbedder(c); },
            "JinaEmbedder": object sub (hash<EmbedderConfig> c) { return new TestJinaEmbedder(c); },
            "MistralEmbedder": object sub (hash<EmbedderConfig> c) { return new TestMistralEmbedder(c); },
            "OllamaEmbedder": object sub (hash<EmbedderConfig> c) { return new TestOllamaEmbedder(c); },
            "OpenAiEmbedder": object sub (hash<EmbedderConfig> c) { return new TestOpenAiEmbedder(c); },
            "SGLangEmbedder": object sub (hash<EmbedderConfig> c) { return new TestSGLangEmbedder(c); },
            "TogetherEmbedder": object sub (hash<EmbedderConfig> c) { return new TestTogetherEmbedder(c); },
            "VoyageEmbedder": object sub (hash<EmbedderConfig> c) { return new TestVoyageEmbedder(c); },
        };
        addPartCase(1, "cached clients", \cached());
        addPartCase(1, "Voyage clients with TLS options are not shared", \voyageNotShared());
        addPartCase(2, "transient clients", \perCallClients());
        addPartCase(2, "Voyage reranker", \voyageReranker());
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

    static hash<EmbedderConfig> config(string url, hash<auto> opts) {
        return <EmbedderConfig>{"api_key": "test-key", "model": "m", "url": url,
            "options": {"restclient_options": opts}};
    }

    private matrix(string label, code make) {
        TlsClientOptionsMatrix m(self, s, label, sub (string url, hash<auto> opts) {
            RestClientIo::RestClientIo client = make(url, opts);
            hash<auto> body = client.restGet("/").body;
            if (body.ok !== True) {
                throw "TEST-ERROR", sprintf("unexpected response: %y", body);
            }
        });
        m.run();
    }

    cached() {
        checkPki();
        foreach hash<auto> i in (embedders.pairIterator()) {
            code make = i.value;
            matrix(i.key, RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
                return make(EmbedderTlsOptionsBase::config(url, opts)).cached();
            });
        }
    }

    perCallClients() {
        checkPki();
        foreach hash<auto> i in (embedders.pairIterator()) {
            code make = i.value;
            matrix(i.key + " transient", RestClientIo::RestClientIo sub (string url, hash<auto> opts) {
                return make(EmbedderTlsOptionsBase::config(url, opts)).perCall();
            });
        }
    }

    voyageReranker() {
        checkPki();
        TlsClientOptionsMatrix m(self, s, "VoyageReranker", sub (string url, hash<auto> opts) {
            VoyageReranker rr(<RerankerConfig>{"api_key": "test-key", "url": url,
                "options": {"restclient_options": opts}});
            rr.rerank("q", ("a",), 1, {"max_retries": 0});
        });
        m.invalid_err = "HTTPCLIENT-OPTION-ERROR";
        m.run();
    }

    voyageNotShared() {
        checkPki();
        hash<EmbedderConfig> c = config(s.url, {"ssl_ca_file": s.pki.ca_file});
        assertTrue(new TestVoyageEmbedder(c).cached() != new TestVoyageEmbedder(c).cached(), "with TLS options");
        c = config(s.url, {});
        assertTrue(new TestVoyageEmbedder(c).cached() == new TestVoyageEmbedder(c).cached(), "shared without");
    }
}
