# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AssemblyAiDataProviderCommon class definition

/** AssemblyAiDataProviderCommon.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace AssemblyAiDataProvider {
public class AssemblyAiDataProviderCommon inherits DataProvider::AbstractDataProvider {
    public {
        const DefaultAssemblyAiUrl = "https://api.assemblyai.com";

        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "AssemblyAI API key",
                "short_desc": "AssemblyAI API key (sent as bare Authorization header)",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The AssemblyAI API key — sent as the bare `Authorization` "
                    "header value with no `Bearer` / `Token` prefix.",
                "sensitive": True,
                "required_groups": ("client",),
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "Server URL",
                "short_desc": "The URL of the AssemblyAI REST API",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The URL of the AssemblyAI REST API.",
            },
            "region": <DataProviderOptionInfo>{
                "display_name": "Region",
                "short_desc": "US or EU endpoints for regional services",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Regional services use the US or EU endpoint. Voice Agents uses its global endpoint.",
                "allowed_values": AssemblyAiRestConnection::ConnectionScheme.options.region.allowed_values,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("AssemblyAiRestClient::AssemblyAiRestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The AssemblyAI REST client object to use",
                "required_groups": ("client",),
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "Options for the REST client constructor",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options forwarded to the AssemblyAiRestClientIo constructor.",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        *AssemblyAiRestClient::AssemblyAiRestClientIo rest;
    }

    constructor(AssemblyAiRestClient::AssemblyAiRestClientIo rest) {
        self.rest = rest;
    }

    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }
        if (!rest) {
            if (!copts.apikey.val()) {
                throw "CONSTRUCTOR-ERROR",
                    "missing required 'apikey' argument for AssemblyAI API communication";
            }
            hash<auto> opts = (copts.restclient_options ?? {}) + {"apikey": copts.apikey};
            if (exists copts.url) {
                opts.url = copts.url;
            }
            if (exists copts.region) {
                opts.region = copts.region;
            }
            rest = new AssemblyAiRestClient::AssemblyAiRestClientIo(opts);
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
}
