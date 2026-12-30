# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore McpClientDataProviderBase class definition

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

#! Contains all public definitions in the McpClientDataProvider module
public namespace McpClientDataProvider {
#! Base class for MCP client data providers
public class McpClientDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "mcp": <DataProviderOptionInfo>{
                "display_name": "MCP client",
                "short_desc": "The MCP client object",
                "type": AbstractDataProviderType::get(new Type("McpClient")),
                "desc": "The MCP client object to use for API calls",
            },
            "mcpconnection": <DataProviderOptionInfo>{
                "display_name": "MCP connection",
                "short_desc": "The name of the MCP connection",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the MCP connection to use",
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to the MCP server",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The URL to the MCP server (`mcp://` or `mcps://`); the MCP client created from the URL is "
                    "initialized with the server when the first request needs it",
            },
            "client_name": <DataProviderOptionInfo>{
                "display_name": "Client name",
                "short_desc": "Client name for MCP initialization",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The client name to report to the MCP server when using the URL option",
            },
            "client_version": <DataProviderOptionInfo>{
                "display_name": "Client version",
                "short_desc": "Client version for MCP initialization",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The client version to report to the MCP server when using the URL option",
            },
            "tls_options": <DataProviderOptionInfo>{
                "display_name": "TLS options",
                "short_desc": "The TLS client options of the MCP client that the data provider creates",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "The TLS client options of the MCP client that the data provider creates with the `url` "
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
        #! The MCP client
        McpClient mcp;
    }

    #! Creates the object with the given MCP client
    constructor(McpClient mcp) {
        @assert(mcp);
        self.mcp = mcp;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *McpClient mcp = McpClientDataProviderBase::getMcpClient(options);
        # the client of a connection of another class can be one that the connection keeps
        bool new_client = !options.mcp;
        if (!mcp && options.mcpconnection) {
            AbstractConnection conn = get_connection(options.mcpconnection);
            new_client = Class::getClass(conn).getPathName()
                == Class::forName("McpClient::McpConnection").getPathName();
            mcp = conn.get();
        }
        @assert(mcp);
        if (new_client && SandboxManager::isSandboxed()) {
            giveToCaller(mcp);
        }
        self.mcp = mcp;
    }

    #! Returns the MCP client
    McpClient getMcpClient() {
        return mcp;
    }

    #! Initializes the MCP client with the server unless it is already initialized
    /** The data providers call it before each request to the server, so that a client created from the \c url
        option, which is not initialized when the data provider is created, is initialized once, when the first
        request needs it; a client that is already initialized (ex: one of the \c mcpconnection option) is used as
        it is.  The client is shared with the child data providers, and concurrent first requests perform one
        initialization; a failed initialization is tried again by the next request.

        @throw MCP-INIT-ERROR if initialization fails
        @throw MCP-VERSION-ERROR if no compatible protocol version is available

        @see @ref McpClient::McpClient::initializeIfNeeded() "McpClient::initializeIfNeeded()"
    */
    initializeMcpClient() {
        mcp.initializeIfNeeded();
    }

    #! Gives a client that was created for this data provider to the sandboxed code that creates the data provider
    /** Library code creates the client, so no sandbox would own it, and the event provider of sandboxed code could not
        register its callbacks.  The client is given only to the sandboxed code that called the code of this module,
        directly or through the DataProvider module alone.  It is not given to other code that runs for sandboxed code,
        such as the host's, which can keep the data provider for others; no sandbox owns the client then.
    */
    private:internal static giveToCaller(McpClient client) {
        *hash<ImmediateCallerInfo> caller
            = SandboxManager::getImmediateCallerPast(("McpClientDataProvider", "DataProvider"));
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

    #! Returns the MCP client from options
    /** A client created from the \c url option is not initialized; the data providers initialize it when the first
        request needs it (see @ref initializeMcpClient())
    */
    static *McpClient getMcpClient(*hash<auto> options) {
        if (options.mcp) {
            return options.mcp;
        }
        if (options.url) {
            @debug("Creating MCP client from URL: %y", http_mask_url(get_masked_url(options.url)));
            # the TLS client options of the tls_options option; the server's TLS certificate and host name are
            # verified unless they opt out (qore#9130); the client is initialized with the client information when the
            # first request needs it (qore#9607)
            return new McpClient(options.url, {
                "client_info": <McpClientInfo>{
                    "name": options.client_name ?? "QoreDataProvider",
                    "version": options.client_version ?? "1.0",
                },
            } + HttpClientIo::http_client_tls_client_options(options.tls_options));
        }
        return NOTHING;
    }

    #! Returns the MCP client from a connection
    static *McpClient getMcpClientFromConnection(*hash<auto> options) {
        if (options.mcpconnection) {
            @debug("Getting MCP client from connection: %y", options.mcpconnection);
            AbstractConnection conn = get_connection(options.mcpconnection);
            return conn.get();
        }
        return NOTHING;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }
}
}
