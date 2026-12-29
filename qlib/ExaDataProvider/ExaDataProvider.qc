# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ExaDataProvider class definitions

/** ExaDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace ExaDataProvider {
#! Common base for Exa data providers
public class ExaDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const DefaultExaUrl = "https://api.exa.ai";

        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "Exa API key",
                "short_desc": "Exa API key (x-api-key header)",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The Exa API key — sent as the `x-api-key` header.",
                "required": True,
                "sensitive": True,
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "Server URL",
                "short_desc": "Exa server URL",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "URL of the Exa REST API.",
                "default_value": DefaultExaUrl,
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
    }

    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        } else {
            if (!copts.apikey.val()) {
                throw "CONSTRUCTOR-ERROR",
                    "missing required 'apikey' argument for Exa API communication";
            }
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130)
            rest = new ExaRestClient::ExaRestClientIo({
                "url": copts.url,
                "apikey": copts.apikey,
            } + HttpClientIo::http_client_tls_client_options(copts.tls_options));
        }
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

#! The root of the Exa application
/** Every action is generated from the vendored Exa Public API description, so the root is the action set
    itself; see @ref ExaDataProvider::ExaManifest "ExaManifest" for what is exported and why.

    @since %ExaDataProvider 1.0
*/
public class ExaDataProvider inherits RestSchemaActions::RestSchemaActionSetDataProvider {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "exa",
            "type": "ExaDataProvider",
            "supports_children": True,
            "constructor_options": ExaDataProviderCommon::ConstructorOptions,
            "children_can_support_apis": True,
        };
    }

    #! Creates the object from a REST client
    constructor(*RestClient::AbstractRestClient rest)
            : RestSchemaActionSetDataProvider(ExaSchema::getActionSet(), rest) {
    }

    #! Creates the object from options
    constructor(*hash<auto> options)
            : RestSchemaActionSetDataProvider(ExaSchema::getActionSet(),
                ExaDataProvider::getClient(options)) {
    }

    string getName() { return ProviderInfo.name; }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns a client built from constructor options
    private static ExaRestClient::ExaRestClientIo getClient(*hash<auto> options) {
        # the tls_options option is checked here, as the options are checked after the client is created: a
        # value that is not a hash is refused without the value, which can hold secrets (qore#9130)
        if (exists options.tls_options && options.tls_options.typeCode() != NT_HASH) {
            throw "OPTION-VALUE-ERROR", sprintf("option \"tls_options\" of type \"*hash\" cannot be assigned a "
                "value of type %y", options.tls_options.type());
        }
        if (options.restclient) {
            return options.restclient;
        }
        # the TLS client options of the tls_options option; the server's TLS certificate and host name are verified
        # unless they opt out (qore#9130)
        return new ExaRestClient::ExaRestClientIo(options - ("restclient", "tls_options")
            + HttpClientIo::http_client_tls_client_options(options.tls_options));
    }
}

public class ExaDataProviderFactory inherits AbstractDataProviderFactory {
    private {
        static Class cls = new Class("ExaDataProvider");
        const FactoryInfo = <DataProviderFactoryInfo>{
            "name": "exa",
            "desc": "Exa neural-search data provider factory",
            "children_can_support_apis": True,
        };
    }
    private hash<DataProviderFactoryInfo> getInfoImpl() { return FactoryInfo; }
    private hash<DataProviderInfo> getProviderInfoImpl() { return ExaDataProvider::ProviderInfo; }
    private Class getClassImpl() { return cls; }
}









}
