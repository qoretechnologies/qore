# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AzureDocumentIntelligenceDataProviderCommon class definition

/** AzureDocumentIntelligenceDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace AzureDocumentIntelligenceDataProvider {
public class AzureDocumentIntelligenceDataProviderCommon
        inherits DataProvider::AbstractDataProvider {
    public {
        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "Azure endpoint URL",
                "short_desc": "Azure Document Intelligence resource URL",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Azure Document Intelligence resource URL — typically "
                    "`https://<resource-name>.cognitiveservices.azure.com`.  "
                    "Find this in the Azure portal under your Document "
                    "Intelligence resource > Keys and Endpoint.",
                "example_value": "https://my-docint.cognitiveservices.azure.com",
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "Subscription key",
                "short_desc": "Azure Document Intelligence subscription key",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Azure Document Intelligence subscription key — sent as "
                    "the `Ocp-Apim-Subscription-Key` header.",
                "sensitive": True,
            },
            "entra_token": <DataProviderOptionInfo>{
                "display_name": "Entra bearer token", "short_desc": "A caller-managed Entra token",
                "type": AbstractDataProviderTypeMap."*string", "sensitive": True,
                "desc": "Access token for `https://cognitiveservices.azure.com/.default`. "
                    "Use instead of `apikey`; the caller replaces expiring tokens.",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("AzureDocumentIntelligenceRestClient::AzureDocumentIntelligenceRestClientIo"),
                    NOTHING, {DTT_ClientOnly: True}),
                "desc": "The Azure Document Intelligence REST client object to use",
            },
            "tls_options": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "The TLS client options of the REST client that the data provider creates",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "The TLS client options of the REST client that the data provider creates when no `restclient` "
                    "is given: "
                    "`ssl_verify_cert`, `ssl_verify_mode`, `accept_all_certs`, `ssl_ca_file`, `ssl_ca_path`, "
                    "`ssl_trust_store`, `ssl_pinned_cert`, `ssl_cert_path`, `ssl_cert_data`, `ssl_cert_der`, "
                    "`ssl_key_path`, `ssl_key_data`, `ssl_key_der` and `ssl_key_password` (see "
                    "`HttpClientIo::HttpClientTlsOptions`); other keys are ignored, and an option with a value of "
                    "the wrong type raises `HTTPCLIENT-OPTION-ERROR`, which names the option but not its value.  "
                    "The settings apply to the origin of the client's URL: a request of the client to another origin "
                    "(ex: a redirect) verifies its server with the trust options only; without a verification setting, "
                    "the server's TLS certificate and host name are verified "
                    "as the process-wide TLS verification mode says, which verifies them by default",
                "sensitive": True,
            },
        };
    }

    private {
        *AzureDocumentIntelligenceRestClient::AzureDocumentIntelligenceRestClientIo rest;
    }

    constructor(AzureDocumentIntelligenceRestClient::AzureDocumentIntelligenceRestClientIo rest) {
        self.rest = rest;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }
        if (!rest) {
            if (!copts.url.val()) {
                throw "CONSTRUCTOR-ERROR",
                    "missing required 'url' argument for Azure Document Intelligence";
            }
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130)
            rest = new AzureDocumentIntelligenceRestClient::AzureDocumentIntelligenceRestClientIo({
                "url":    copts.url,
            } + copts{"apikey", "entra_token"} + HttpClientIo::http_client_tls_client_options(copts.tls_options));
        }
    }

    #! Returns the resource-scoped references offered by this provider
    /** @return supported reference names */
    *hash<string, bool> getSupportedReferenceData() {
        return {"models": True, "classifiers": True, "operations": True};
    }

    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        return AzureDocumentIntelligenceReferences::get(rest, type, action_opts);
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}
}
