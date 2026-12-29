# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GoogleDocumentAiDataProviderCommon class definition

/** GoogleDocumentAiDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

public namespace GoogleDocumentAiDataProvider {
public class GoogleDocumentAiDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const DefaultRegion = "us";

        const ConstructorOptions = {
            "gcp_project_id": <DataProviderOptionInfo>{
                "display_name": "GCP project ID",
                "short_desc": "GCP project that owns the Document AI processors",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "GCP project ID — used to build the processor URL.",
                "required": True,
                "example_value": "my-gcp-project-123",
            },
            "gcp_region": <DataProviderOptionInfo>{
                "display_name": "GCP region",
                "short_desc": "Document AI processor region",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Document AI region (e.g. `us`, `eu`).  Determines the "
                    "regional endpoint hostname.",
                "default_value": DefaultRegion,
                "allowed_values": GoogleDocumentAiRestClientBase::Regions,
                "allowed_values_creatable": True,
            },
            "gcp_sa_json_path": <DataProviderOptionInfo>{
                "display_name": "Google credential location",
                "short_desc": "Location of a service-account or authorized-user credential file",
                "type": AbstractDataProviderType::get(StringOrNothingType, NOTHING, {
                    DTT_FromLocation: True,
                }),
                "desc": "Location of a GCP service-account or authorized-user credential file, "
                    "read via the `FileLocationHandler` module (a bare path or any registered "
                    "scheme: `file://`, `http(s)://`, `sftp://`, ...).  When omitted, "
                    "Application Default Credentials are used.",
                "sensitive": True,
            },
            "gcp_quota_project_id": <DataProviderOptionInfo>{
                "display_name": "Quota project",
                "short_desc": "Optional project used for API quota and billing",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Overrides the environment and credential file quota project. This is independent of the resource project.",
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "Endpoint",
                "short_desc": "Optional explicit Document AI service origin",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Trusted HTTPS origin; defaults to the regional Document AI endpoint. Loopback HTTP is supported for tests.",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo"),
                    NOTHING, {DTT_ClientOnly: True}),
                "desc": "The Google Document AI REST client object to use",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the `GoogleDocumentAiRestClientIo` constructor, such as the trust options "
                    "`ssl_ca_file`, `ssl_ca_path` or `ssl_trust_store` for a server or token endpoint with a "
                    "certificate of a private CA; only used if a client object is created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };

        const Scopes = ("https://www.googleapis.com/auth/cloud-platform",);
    }

    private {
        *GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo rest;
        string project_id;
        string region = DefaultRegion;
        *string sa_json_path;
        #! the client supplied to the provider, when the provider re-creates it with other credentials: it keeps the
        #! owner of its connection manager, which the re-created client shares
        *GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo source_rest;
    }

    constructor(GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo rest,
            string project_id, *string region, *string sa_json_path) {
        self.rest = rest;
        self.project_id = project_id;
        if (region.val()) {
            self.region = region;
        }
        self.sa_json_path = sa_json_path;
        GoogleDocumentAiResources::prefix(project_id, self.region);
        GoogleDocumentAiRestClientBase::normalizeEndpoint(rest.getUrl(), self.region);
        if (sa_json_path.val()) {
            # Preserve the legacy injected-client constructor's explicit credential selection.
            self.rest = recreateClient(rest, {"gcp_sa_json_path": sa_json_path});
        }
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (!copts.gcp_project_id.val()) {
            throw "CONSTRUCTOR-ERROR",
                "missing required 'gcp_project_id' argument for Google Document AI";
        }
        project_id = copts.gcp_project_id;
        if (copts.gcp_region.val()) {
            region = copts.gcp_region;
        }
        sa_json_path = copts.gcp_sa_json_path;
        GoogleDocumentAiResources::prefix(project_id, region);
        if (copts.restclient) {
            rest = copts.restclient;
            if (copts.hasKey("gcp_sa_json_path") || copts.hasKey("gcp_quota_project_id")) {
                rest = recreateClient(rest, copts{"gcp_sa_json_path", "gcp_quota_project_id"});
            }
        } else {
            # the options of the provider take precedence over those of the client
            rest = new GoogleDocumentAiRestClientIo((copts.restclient_options ?? {})
                + copts{"url", "gcp_sa_json_path", "gcp_quota_project_id"} + {"gcp_region": region});
        }
        GoogleDocumentAiRestClientBase::normalizeEndpoint(rest.getUrl(), region);
    }

    #! Re-creates a supplied client with other credentials
    /** The new client shares the connection manager of the supplied client, which checks its servers with the TLS
        settings of the manager: without it, a client whose shared manager pins the server's certificate would be
        re-created with a manager of its own without the pin, and with the client's verification opt-outs, which rely
        on the pin (qore#8723).  The supplied client is kept, so that a manager that it owns stays open while the
        provider uses the new client; as with @ref RestClientIo::RestClientIo::copyWithUrl() "copyWithUrl()", closing
        the supplied client (@ref RestClientIo::RestClientIo::close() "close()") closes the shared manager, and with
        it the provider's client

        @param rest the supplied client
        @param opts the options that replace those of the supplied client
    */
    private:internal GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo recreateClient(
            GoogleDocumentAiRestClient::GoogleDocumentAiRestClientIo rest, hash<auto> opts) {
        source_rest = rest;
        # the re-created client masks as the supplied client does, from before it sends a request (qore#8810)
        # the client created for restricted calling code holds the logger in a RestrictedLogger (A2; update_options
        # is kept for borrowers)
        hash<auto> copts = Logger::LoggerWrapper::restrictLogger(rest.getConstructorOptions() + opts)
            + {"url_path_mask_source": rest};
        return new GoogleDocumentAiRestClientIo(copts, rest.getConnectionManager());
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise.  \c source_rest is only retained to keep the supplied client's shared connection manager open and
        is not used for requests by this provider, so its own logger is not changed here.

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Posts a Document AI request through the authenticated client
    private hash<auto> doDocAiRequest(string path, hash<auto> body) {
        return rest.restPost(path, body).body;
    }
}
}
