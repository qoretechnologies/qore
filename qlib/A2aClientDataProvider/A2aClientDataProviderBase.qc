# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore A2aClientDataProviderBase class definition

/*  Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the A2aClientDataProvider module
public namespace A2aClientDataProvider {
#! Base class for A2A client data providers
public class A2aClientDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "a2a": <DataProviderOptionInfo>{
                "display_name": "A2A client",
                "short_desc": "The A2A client object",
                "type": AbstractDataProviderType::get(new Type("A2aClient")),
                "desc": "The A2A client object to use for API calls",
            },
            "a2aconnection": <DataProviderOptionInfo>{
                "display_name": "A2A connection",
                "short_desc": "The name of the A2A connection",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the A2A connection to use",
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to the A2A agent",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The URL to the A2A agent (`a2a://` or `a2as://`)",
            },
            "tls_options": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "The TLS client options of the A2A client that the data provider creates",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "The TLS client options of the A2A client that the data provider creates with the `url` "
                    "option: "
                    ""
                    "`ssl_verify_cert`, `ssl_verify_mode`, `accept_all_certs`, `ssl_ca_file`, `ssl_ca_path`, "
                    "`ssl_trust_store`, `ssl_pinned_cert`, `ssl_cert_path`, `ssl_cert_data`, `ssl_cert_der`, "
                    "`ssl_key_path`, `ssl_key_data`, `ssl_key_der` and `ssl_key_password` (see "
                    "`HttpClientIo::HttpClientTlsOptions`); other keys are ignored, and an option with a value of "
                    "the wrong type raises `HTTPCLIENT-OPTION-ERROR`, which names the option but not its value.  "
                    "The settings apply to the origin of the URL: a request of the client to another origin (ex: a "
                    "redirect) verifies its server with the trust options only; without a verification setting, the "
                    "server's TLS certificate and host name are verified "
                    "as the process-wide TLS verification mode says, which verifies them by default",
                "sensitive": True,
            },
        };
    }

    private {
        #! The A2A client
        A2aClient a2a;
    }

    #! Creates the object with the given A2A client
    constructor(A2aClient a2a) {
        @assert(a2a);
        self.a2a = a2a;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *A2aClient a2a = A2aClientDataProviderBase::getA2aClient(options);
        # the client of a connection of another class can be one that the connection keeps
        bool new_client = !options.a2a;
        if (!a2a && options.a2aconnection) {
            AbstractConnection conn = get_connection(options.a2aconnection);
            new_client = Class::getClass(conn).getPathName()
                == Class::forName("A2aClient::A2aConnection").getPathName();
            a2a = conn.get();
        }
        @assert(a2a);
        if (new_client && SandboxManager::isSandboxed()) {
            giveToCaller(a2a);
        }
        self.a2a = a2a;
    }

    #! Returns the A2A client
    A2aClient getA2aClient() {
        return a2a;
    }

    #! Gives a client that was created for this data provider to the sandboxed code that creates the data provider
    /** Library code creates the client, so no sandbox would own it, and the event provider of sandboxed code could not
        register its callbacks.  The client is given only to the sandboxed code that called the code of this module,
        directly or through the DataProvider module alone.  It is not given to other code that runs for sandboxed code,
        such as the host's, which can keep the data provider for others; no sandbox owns the client then.
    */
    private:internal static giveToCaller(A2aClient client) {
        *hash<ImmediateCallerInfo> caller
            = SandboxManager::getImmediateCallerPast(("A2aClientDataProvider", "DataProvider"));
        if (!caller || caller.library || exists caller."module" || !SandboxManager::isCallingCodeSandboxed()) {
            return;
        }
        try {
            SandboxManager::transferObjectToCaller(client);
        } catch (hash<ExceptionInfo> ex) {
            # the client is not the caller's, or no sandbox of the caller owns objects
            if (ex.err != "SANDBOX-ACCESS-ERROR") {
                rethrow;
            }
        }
    }

    #! Returns the A2A client from options
    static *A2aClient getA2aClient(*hash<auto> options) {
        if (options.a2a) {
            return options.a2a;
        }
        if (options.url) {
            @debug("Creating A2A client from URL: %y", mask_diagnostic_url(options.url));
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130)
            return new A2aClient(options.url, HttpClientIo::http_client_tls_client_options(options.tls_options));
        }
        return NOTHING;
    }

    #! Returns the A2A client from a connection
    static *A2aClient getA2aClientFromConnection(*hash<auto> options) {
        if (options.a2aconnection) {
            @debug("Getting A2A client from connection: %y", options.a2aconnection);
            AbstractConnection conn = get_connection(options.a2aconnection);
            return conn.get();
        }
        return NOTHING;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }
}
}
