# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ChromaDataProviderCommon class definition

/** ChromaDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace ChromaDataProvider {
public class ChromaDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const DefaultChromaUrl = "http://localhost:8000";

        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "Server URL",
                "short_desc": "Chroma server URL",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "URL of the Chroma server.",
                "default_value": DefaultChromaUrl,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "Optional Bearer token (Chroma Cloud / proxied)",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Optional API key for Chroma Cloud / reverse-proxied deployments.",
                "sensitive": True,
            },
            "tenant": <DataProviderOptionInfo>{
                "display_name": "Tenant",
                "short_desc": "Chroma tenant",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Chroma tenant name.",
                "default_value": "default_tenant",
            },
            "database": <DataProviderOptionInfo>{
                "display_name": "Database",
                "short_desc": "Chroma database",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Chroma database name.",
                "default_value": "default_database",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The REST client object to use",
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
        *RestClientIo::RestClientIo rest;
        string tenant = "default_tenant";
        string database = "default_database";
    }

    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }
        if (copts.tenant.val()) {
            tenant = copts.tenant;
        }
        if (copts.database.val()) {
            database = copts.database;
        }
        if (!rest) {
            hash<auto!> opts = {
                "url": copts.url ?? DefaultChromaUrl,
            };
            if (copts.apikey.val()) {
                opts.apikey = copts.apikey;
            }
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130)
            rest = new ChromaRestClient::ChromaRestClientIo(opts
                + HttpClientIo::http_client_tls_client_options(copts.tls_options));
        }
    }

    private string collectionPath(string collection_id, string subpath) {
        return sprintf("/api/v2/tenants/%s/databases/%s/collections/%s%s",
            tenant, database, collection_id, subpath);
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
