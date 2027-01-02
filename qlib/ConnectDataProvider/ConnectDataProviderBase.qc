# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectDataProviderBase.qc Connect root data provider

/*  ConnectDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace ConnectDataProvider {

#! Options for creating a ConnectDataProvider
public hashdecl ConnectDataProviderOptions {
    #! Connect server URL (e.g., \c "https://example.com:8080")
    string url;
    #! Codec name (\c "yaml", \c "json", or \c "cbor"); default: \c "yaml"
    *string codec;
    #! Compression encoding (\c "gzip" or \c "deflate")
    *string encoding;
    #! Default timeout in milliseconds
    *int timeout_ms;
    #! Accept all server certificates (for testing)
    /** The server is verified if this option is not @ref True "True", unless the \c ssl option has \c ssl_verify_cert
        @ref False "False"
    */
    *bool accept_all_certs;
    #! TLS client options: the CA certificates, the pinned certificate, the client certificate and \c ssl_verify_cert
    /** The keys are those of @ref ConnectDataProvider::ConnectConnection::TlsOptions; see the \c ssl option of
        @ref Connect::ConnectClientOptions "ConnectClientOptions"

        @since %ConnectDataProvider 1.4
    */
    *hash<auto> ssl;
    #! HTTP protocol: \c "auto", \c "h2", or \c "h3"
    *string protocol;
    #! Enable service discovery via reflection (default: True)
    *bool use_discovery;
}

#! Connect RPC root data provider
/** Provides DataProvider integration for Connect RPC services.

    When \c use_discovery is enabled (the default), the provider attempts to
    discover available services via the server's built-in reflection service
    (\c qore.connect.reflection).  If reflection is available, child provider
    names are populated automatically; otherwise the provider silently falls
    back to accepting any service name dynamically.

    @par Example
    @code{.py}
auto provider = new ConnectDataProvider({"url": "https://example.com:8080"});
auto result = provider.getChildProvider("Greeter").getChildProvider("SayHello")
    .doRequest({"name": "World"});
    @endcode
*/
public class ConnectDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "connect",
            "desc": "Connect RPC data provider; children are service names",
            "type": "ConnectDataProvider",
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_records": False,
            "children_can_support_observers": True,
            "constructor_options": ConstructorOptions,
        };

        #! The options of the client certificate and its private key
        const ClientCertOptions = ("ssl_cert_path", "ssl_cert_data", "ssl_cert_der", "ssl_key_path", "ssl_key_data",
            "ssl_key_der", "ssl_key_password");

        #! Constructor options
        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "Connect server URL",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The Connect server URL (e.g., `https://example.com:8080`)",
                "required": True,
                "example_value": "https://localhost:8080",
            },
            "codec": <DataProviderOptionInfo>{
                "display_name": "Codec",
                "short_desc": "Serialization codec",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The codec for message serialization: `yaml` (default), `json`, or `cbor`",
                "default_value": "yaml",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "yaml", "display_name": "YAML",
                        "desc": "YAML codec with full Qore type fidelity"},
                    <AllowedValueInfo>{"value": "json", "display_name": "JSON",
                        "desc": "JSON codec (`json` module required)"},
                    <AllowedValueInfo>{"value": "cbor", "display_name": "CBOR",
                        "desc": "CBOR binary codec (`json` module >= 1.12 required)"},
                ),
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Compression",
                "short_desc": "Compression encoding",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Per-message compression encoding for streaming: `gzip` or `deflate`",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "gzip", "display_name": "Gzip",
                        "desc": "Standard `gzip` compression (RFC 1952)"},
                    <AllowedValueInfo>{"value": "deflate", "display_name": "Deflate",
                        "desc": "Raw `deflate` compression (RFC 1951)"},
                ),
            },
            "timeout_ms": <DataProviderOptionInfo>{
                "display_name": "Timeout",
                "short_desc": "Default timeout (ms)",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Default request timeout in milliseconds",
                "example_value": 30000,
            },
            "accept_all_certs": <DataProviderOptionInfo>{
                "display_name": "Accept all certs",
                "short_desc": "Accept all TLS certificates",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "Accept all server TLS certificates without validation (for testing only; by default "
                    "the server is verified)",
                "default_value": False,
            },
            "ssl": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "TLS client options",
                "type": AbstractDataProviderTypeMap."hash",
                "desc": "The TLS client options: `ssl_verify_cert`, the CA certificates that verify the server "
                    "(`ssl_ca_file`, `ssl_ca_path`, `ssl_ca_cert_data` or `ssl_trust_store`), `ssl_pinned_cert`, and "
                    "the client certificate and key (`ssl_cert_path`, `ssl_cert_data`, `ssl_key_path`, "
                    "`ssl_key_data` and `ssl_key_password`)",
                "sensitive": True,
            },
            "protocol": <DataProviderOptionInfo>{
                "display_name": "Protocol",
                "short_desc": "HTTP protocol version",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "HTTP protocol: `auto` (default), `h2` (HTTP/2), or `h3` (HTTP/3)",
                "default_value": "auto",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "auto", "display_name": "Auto",
                        "desc": "Auto-detect protocol (tries HTTP/3, falls back to HTTP/2)"},
                    <AllowedValueInfo>{"value": "h2", "display_name": "HTTP/2",
                        "desc": "HTTP/2 over TLS (`h2` ALPN negotiation)"},
                    <AllowedValueInfo>{"value": "h3", "display_name": "HTTP/3",
                        "desc": "HTTP/3 over QUIC (requires QUIC support in the Qore runtime)"},
                ),
            },
            "use_discovery": <DataProviderOptionInfo>{
                "display_name": "Use discovery",
                "short_desc": "Enable service discovery via reflection",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "Enable automatic service discovery via the Connect reflection service "
                    "(default: True)",
                "default_value": True,
            },
        };
    }

    private {
        #! Provider options
        hash<ConnectDataProviderOptions> m_opts;

        #! Discovered service map (service name -> service descriptor hash)
        *hash<string, hash<auto>> m_service_map;
    }

    #! Creates the provider from typed options
    /** @param options provider options

        @throw CONNECT-PROVIDER-ERROR if the URL is not provided
    */
    constructor(hash<ConnectDataProviderOptions> options) {
        m_opts = options;
        env_proof = EnvReferenceProof::takeForHolder(ConnectDataProvider::getTlsLocations(m_opts));
        tryDiscover();
    }

    #! Creates the provider from untyped options (e.g., from factory)
    constructor(*hash<auto> options) {
        if (!options.url) {
            throw "CONNECT-PROVIDER-ERROR", "'url' option is required";
        }
        m_opts = cast<hash<ConnectDataProviderOptions>>(options);
        env_proof = EnvReferenceProof::takeForHolder(ConnectDataProvider::getTlsLocations(m_opts));
        tryDiscover();
    }

    #! Returns the provider name
    /** @return the URL of the server, with any password masked, as in the description: the name is shown with the
        provider's information to any code that reads it
    */
    string getName() {
        return get_masked_url(m_opts.url);
    }

    #! Returns provider description
    *string getDesc() {
        return sprintf("Connect RPC provider for %s", get_masked_url(m_opts.url));
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership)
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();

        #! The permission to replace the environment variable references in the locations of the TLS files
        transient *EnvReferenceProof env_proof;
    }

    #! Returns the options
    /** @return the options of the provider, with the credentials that they hold: the login in the URL, and the client
        key and its password in the \c ssl option
    */
    hash<ConnectDataProviderOptions> getOptions() {
        return m_opts;
    }

    #! Returns a child provider for the given service name
    /** If discovery succeeded and the service is known, passes the service
        descriptor to the child provider for type-aware navigation.
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        if (m_service_map{name}) {
            return new ConnectServiceDataProvider(name, m_opts, m_service_map{name}, env_proof);
        }
        return new ConnectServiceDataProvider(name, m_opts, env_proof);
    }

    #! Returns known child provider names
    /** Returns discovered service names if reflection succeeded, otherwise empty.
    */
    private *list<string> getChildProviderNamesImpl() {
        if (m_service_map) {
            return keys m_service_map;
        }
        return ();
    }

    #! Returns provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Attempts service discovery via reflection
    /** Silently falls back if reflection is not available.
    */
    private tryDiscover() {
        if (!(m_opts.use_discovery ?? True)) {
            return;
        }
        try {
            Connect::ConnectClient client = createClient();
            on_exit {
                client.shutdown();
            }
            Connect::ConnectReflectionClient refl(client);
            hash<string, hash<auto>> all = refl.discoverAll();
            m_service_map = all;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # Silently fall back — server may not support reflection
            m_service_map = NOTHING;
        }
    }

    #! Returns the options of the Connect client for the options of a provider or a connection
    /** The server is verified unless the options turn the verification off by name: \c accept_all_certs
        @ref True "True", or \c ssl_verify_cert @ref False "False" in the \c ssl option

        @param opts the options of the provider

        @return the options of the Connect client

        @note With any TLS client option, the server is verified in the process-wide mode
        @ref Qore::TlsVerifyMode "TlsVerifyMode::Tolerant" too, unless \c ssl_verify_cert is @ref False "False" or
        \c accept_all_certs is @ref True "True"

        @throw CONNECT-OPTION-ERROR \c accept_all_certs is @ref True "True" and \c ssl_verify_cert is
        @ref True "True": the options contradict each other; or the \c ssl option has an unknown key
        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value

        @since %ConnectDataProvider 1.4
    */
    static hash<Connect::ConnectClientOptions> getClientOptions(hash<ConnectDataProviderOptions> opts) {
        if (*list<string> unknown = keys (opts.ssl - ConnectConnection::TlsOptions)) {
            throw "CONNECT-OPTION-ERROR", sprintf("option \"ssl\" has the unknown TLS client options %y; expecting "
                "any of %y", unknown, ConnectConnection::TlsOptions);
        }
        hash<Connect::ConnectClientOptions> rv = <Connect::ConnectClientOptions>{
            "protocol": opts.protocol,
            "ssl": HttpClientIo::http_client_tls_client_options(opts.ssl),
        };
        bool accept_all = opts.accept_all_certs ?? False;
        *bool verify = rv.ssl.ssl_verify_cert;
        if (accept_all && verify) {
            throw "CONNECT-OPTION-ERROR", "option \"accept_all_certs\" is True, which turns the verification of the "
                "server off, but option \"ssl_verify_cert\" is True, which asks for it; give only one of them";
        }
        # with an explicit ssl_verify_cert option, accept_all_certs False says nothing more: it is the default
        if (accept_all || !exists verify) {
            rv.accept_all_certs = accept_all;
        }
        return rv;
    }

    #! Returns the options of a client that a provider creates, with the files read whose locations have a reference
    /** To be called while the permission to replace environment variable references is in force (see
        @ref Util::EnvReferenceProof::grant() "EnvReferenceProof::grant()"): a client that is created for code
        restricted from external information belongs to that code and gets no permission itself, so the client
        certificate and its key are read here if their locations have a reference; getClientOptions() does the same for
        the CA certificates.  Any other location is given to the client as it is

        @param opts the options of the provider

        @return the options as getClientOptions() gives them, with \c client_cert and \c client_pk in place of the
        options of a client certificate whose location has a reference to an environment variable

        @throw ENV-SUBSTITUTION-ERROR a location has a reference to an environment variable that is not replaced for the
        calling code; see also getClientOptions() and
        @ref ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions()
        "HttpConnection::getAsyncTlsManagerOptions()"

        @since %ConnectDataProvider 1.9
    */
    static hash<Connect::ConnectClientOptions> getClientOptionsWithFiles(hash<ConnectDataProviderOptions> opts) {
        hash<Connect::ConnectClientOptions> rv = getClientOptions(opts);
        if (!(select (rv.ssl.ssl_cert_path, rv.ssl.ssl_key_path),
            $1.typeCode() == NT_STRING && has_env_reference($1))) {
            return rv;
        }
        hash<auto> cert = rv.ssl{ClientCertOptions};
        hash<auto> tls = ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(cert);
        rv.ssl = rv.ssl - ClientCertOptions + tls{("client_cert", "client_pk")};
        return rv;
    }

    #! Returns the locations of the TLS files in the options of a provider
    /** A provider creates its clients when they are used, also for sandboxed code that it was lent to; so it takes the
        permission to replace the environment variable references in these locations when it is created (see
        @ref Util::EnvReferenceProof::takeForHolder() "EnvReferenceProof::takeForHolder()")

        @param opts the options of the provider

        @return the locations as they were given; an option that is not set has no value in the list

        @since %ConnectDataProvider 1.9
    */
    static list<auto> getTlsLocations(hash<ConnectDataProviderOptions> opts) {
        return (opts.ssl.ssl_ca_file, opts.ssl.ssl_ca_path, opts.ssl.ssl_cert_path, opts.ssl.ssl_key_path);
    }

    #! Creates a Connect client from options
    /** @return a new ConnectClient instance
    */
    private Connect::ConnectClient createClient() {
        Connect::AbstractConnectCodec codec = ConnectMethodDataProvider::createCodecStatic(m_opts);
        *EnvReferenceGrant env_grant = env_proof ? env_proof.grant() : NOTHING;
        return new Connect::ConnectClient(m_opts.url, codec,
            getClientOptionsWithFiles(m_opts));
    }
}

} # namespace ConnectDataProvider
