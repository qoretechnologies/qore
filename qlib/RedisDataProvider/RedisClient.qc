# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RedisDataProvider module definition

/* RedisClient.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RedisDataProvider module
public namespace RedisDataProvider {
#! Redis RESP protocol client
/** This class implements the Redis Serialization Protocol (RESP) for communication
    with Redis servers.

    @par RESP Protocol Overview
    Redis uses a simple text-based protocol called RESP (REdis Serialization Protocol):
    - Simple Strings: +OK\\r\\n
    - Errors: -ERR message\\r\\n
    - Integers: :1000\\r\\n
    - Bulk Strings: $5\\r\\nhello\\r\\n (or $-1\\r\\n for null)
    - Arrays: *2\\r\\n$3\\r\\nfoo\\r\\n$3\\r\\nbar\\r\\n (or *-1\\r\\n for null)

    @par Example
    @code{.py}
    RedisClient client({"host": "localhost", "port": 6379});
    client.connect();
    client.command("SET", "mykey", "myvalue");
    auto val = client.command("GET", "mykey");
    printf("Value: %y\n", val);  # "myvalue"
    @endcode
*/
public class RedisClient inherits Qore::Serializable, Logger::LoggerWrapper {
    public {
        #! Default Redis port
        const DefaultPort = 6379;

        #! Default connection timeout
        const DefaultConnectTimeout = 30s;

        #! Default operation timeout
        const DefaultTimeout = 30s;

        #! Default maximum response size in bytes (0 = no limit)
        const DefaultMaxResponseSize = 0;

        #! Default maximum nesting depth for RESP arrays (0 = no limit)
        const DefaultMaxArrayDepth = 0;

        #! Default maximum total elements decoded in a RESP array response (0 = no limit)
        const DefaultMaxArrayElements = 0;

        #! Chunk size used when reading bulk strings so a stated length never pre-allocates before data arrives
        const ReadChunkSize = 65536;

        #! CRLF terminator for RESP protocol
        const CRLF = "\r\n";
    }

    private {
        #! The socket for Redis communication
        Qore::Socket sock();

        #! The Redis server host
        string host = "localhost";

        #! The Redis server port
        int port = DefaultPort;

        #! Optional password for authentication
        *string password;

        #! Optional username for ACL authentication (Redis 6.0+)
        *string username;

        #! Database number to select
        int db = 0;

        #! Connection timeout
        timeout connect_timeout = DefaultConnectTimeout;

        #! Operation timeout
        timeout io_timeout = DefaultTimeout;

        #! Whether to use TLS
        bool tls = False;

        #! TLS/SSL context options
        *hash<auto> ssl_opts;

        #! The TLS verification setting; NOTHING = the process-wide TLS verification mode applies (qore#8721)
        *bool ssl_verify_cert;

        #! The trust store of the CA certificates that verify the server; NOTHING = the system's CA certificates (qore#8969)
        *SSLTrustStore ca_trust_store;

        #! Whether we are connected
        bool connected = False;

        #! Maximum response size in bytes (0 = no limit)
        int max_response_size = DefaultMaxResponseSize;

        #! The highest maximum response size in bytes (0 = any); it is only ever lowered (qore#10305)
        int max_response_size_limit = 0;

        #! Protects changes of the maximum response size and its limit
        Mutex max_size_lock();

        #! Maximum nesting depth for RESP arrays (0 = no limit)
        int max_array_depth = DefaultMaxArrayDepth;

        #! Maximum total elements in a RESP array response (0 = no limit)
        int max_array_elements = DefaultMaxArrayElements;

    }

    #! Restores the client; code restricted from the network cannot deserialize one (qore#6943)
    /** A deserialized client is created without its constructor, whose @ref Qore::DOM_NETWORK "NETWORK" domain
        would refuse such code; it would connect to the server of its data with the module's access
    */
    private:internal deserializeMembers(*hash<auto> members) {
        check_creator_domain_access(DOM_NETWORK, "deserializing a Redis client");
        # the members with initializers are initialized here, as this method is defined
        sock = new Qore::Socket();
        host = "localhost";
        port = DefaultPort;
        db = 0;
        connect_timeout = DefaultConnectTimeout;
        io_timeout = DefaultTimeout;
        tls = False;
        max_response_size = DefaultMaxResponseSize;
        max_response_size_limit = 0;
        max_size_lock = new Mutex();
        max_array_depth = DefaultMaxArrayDepth;
        max_array_elements = DefaultMaxArrayElements;
        # the socket and the connection state are not data, and the logger of the parent class is not this class's
        self += members - ("sock", "connected", "logger", "max_size_lock");
        # a deserialized client is not connected
        connected = False;
    }

    #! Creates the Redis client with the given options
    /** @param opts a hash with the following keys:
        - \c host: the Redis server hostname (default: "localhost")
        - \c port: the Redis server port (default: 6379)
        - \c password: optional password for authentication
        - \c username: optional username for ACL authentication (Redis 6.0+)
        - \c db: database number to select (default: 0)
        - \c connect_timeout: connection timeout (default: 30s)
        - \c timeout: operation timeout (default: 30s)
        - \c tls: whether to use TLS (default: False)
        - \c ssl_opts: TLS/SSL context options
        - \c ssl_verify_cert: @ref True "True": verify the certificate chain and the host name of the server in TLS
          connections; @ref False "False": do not verify the server; if not given, the process-wide TLS verification
          mode applies (see set_global_tls_verify_mode()), which verifies the server by default, and the CA
          certificates of \c ssl_ca_file or \c ssl_ca_cert_data turn the verification on
        - \c ssl_ca_cert_data: (string or binary) CA certificates in PEM format, or one in DER format, that the server
          is verified against instead of the CA certificates of the system; an empty value counts as not set (see
          @ref ConnectionProvider::AbstractConnection::getCaTrustStore() "AbstractConnection::getCaTrustStore()")
        - \c ssl_ca_file: a location of a file with CA certificates in PEM format, read when the client is created,
          that the server is verified against instead of the CA certificates of the system; an empty value counts as
          not set; with \c ssl_ca_cert_data, the server is verified against the certificates of both
        - \c no_connect: if @ref True "True", the client is not connected by the constructor (default: False)
        - \c max_response_size: (int) maximum response size in bytes (default: 0 = no limit; with pipeline(), counts
          all answers of the pipeline together)
        - \c max_array_depth: (int) maximum nesting depth for RESP arrays (default: 0 = no limit)
        - \c max_array_elements: (int) maximum total elements decoded in a RESP array response (default: 0 = no limit;
          with pipeline(), counts all answers of the pipeline together)

        @throw REDIS-OPTION-ERROR the \c ssl_verify_cert option is not a boolean, or the \c ssl_ca_file or
        \c ssl_ca_cert_data option is invalid (not a string, or it holds no certificate in PEM format, a private key
        or a malformed certificate), or \c max_response_size, \c max_array_depth, or \c max_array_elements is negative
        @throw FILE-OPEN2-ERROR (or another error of the read) the location of the \c ssl_ca_file option cannot be read

        @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
            the network cannot create the client; a client that the host created and lent connects for the code that
            it is lent to (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    constructor(*hash<auto> opts) [dom=NETWORK] {
        if (opts.host) {
            host = opts.host;
        }
        if (opts.port) {
            @assert(opts.port > 0 && opts.port <= 65535, "invalid port number: %d", opts.port);
            port = opts.port;
        }
        password = opts.password;
        username = opts.username;
        if (opts.db) {
            @assert(opts.db >= 0, "invalid database number: %d", opts.db);
            db = opts.db;
        }
        if (opts.connect_timeout) {
            connect_timeout = opts.connect_timeout;
        }
        if (opts.timeout) {
            io_timeout = opts.timeout;
        }
        if (opts.tls) {
            tls = opts.tls;
        }
        if (opts.ssl_opts) {
            ssl_opts = opts.ssl_opts;
        }
        if (exists opts.ssl_verify_cert) {
            if (opts.ssl_verify_cert.typeCode() != NT_BOOLEAN) {
                throw "REDIS-OPTION-ERROR", sprintf("the ssl_verify_cert option must be a boolean; got type %y",
                    opts.ssl_verify_cert.type());
            }
            ssl_verify_cert = opts.ssl_verify_cert;
        }
        # the CA certificates that verify the server, the only trust of the client (qore#8969); a trust store turns the
        # verification on unless ssl_verify_cert is False, as for the HTTP clients
        ca_trust_store = ConnectionProvider::AbstractConnection::getCaTrustStore(opts, "REDIS-OPTION-ERROR");
        if (ca_trust_store && !exists ssl_verify_cert) {
            ssl_verify_cert = True;
        }
        if (exists opts.max_response_size) {
            max_response_size = checkLimitOption(opts.max_response_size, "max_response_size");
        }
        if (exists opts.max_array_depth) {
            max_array_depth = checkLimitOption(opts.max_array_depth, "max_array_depth");
        }
        if (exists opts.max_array_elements) {
            max_array_elements = checkLimitOption(opts.max_array_elements, "max_array_elements");
        }
        # Auto-connect unless disabled
        if (!opts.no_connect) {
            connect();
        }
    }

    #! Validates a non-negative integer limit option
    private static int checkLimitOption(auto val, string name) {
        if (val.typeCode() != NT_INT || val < 0) {
            throw "REDIS-OPTION-ERROR", sprintf("the %s option must be a non-negative integer; got %s",
                name, val.typeCode() == NT_INT ? sprintf("%d", val) : sprintf("type %y", val.type()));
        }
        return val;
    }

    #! Returns the maximum response size in bytes (0 = no limit)
    int getMaxResponseSize() {
        return max_response_size;
    }

    #! Sets the maximum response size in bytes (0 = no limit)
    /** A higher value than the limit of the client, or 0, sets the limit if there is one (see
        @ref limitMaxResponseSize())
    */
    setMaxResponseSize(int max_size) {
        checkLimitOption(max_size, "max_response_size");
        AutoLock al(max_size_lock);
        max_response_size = getLimitedResponseSize(max_size);
    }

    #! Lowers the highest maximum response size that the client can have
    /** After this call, setMaxResponseSize() with a higher value, or with 0 (no limit), sets the limit given here; a
        maximum response size that is higher now, or not set, is lowered at once.  A limit is only ever lowered: a call
        with a higher value than the current limit changes nothing, and there is no way to raise or remove a limit.

        The code that made a client can use this to keep its bound when it gives the client to other code.  Every code
        that has the client can lower the limit, for all users of the client.

        @param limit the limit in bytes, which must be positive

        @throw REDIS-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseSizeLimit()

        @since RedisDataProvider 1.7
    */
    limitMaxResponseSize(int limit) {
        if (limit <= 0) {
            throw "REDIS-OPTION-ERROR", sprintf("the limit of the maximum response size must be positive; got %d",
                limit);
        }
        AutoLock al(max_size_lock);
        if (!max_response_size_limit || limit < max_response_size_limit) {
            max_response_size_limit = limit;
        }
        max_response_size = getLimitedResponseSize(max_response_size);
    }

    #! Returns the highest maximum response size that the client can have; 0 means any
    /** @since RedisDataProvider 1.7
    */
    int getMaxResponseSizeLimit() {
        return max_response_size_limit;
    }

    #! Returns the given maximum response size, lowered to the limit of the client if there is one
    private:internal int getLimitedResponseSize(int max_size) {
        return max_response_size_limit && (!max_size || max_size > max_response_size_limit)
            ? max_response_size_limit
            : max_size;
    }

    #! Returns the maximum RESP array nesting depth (0 = no limit)
    int getMaxArrayDepth() {
        return max_array_depth;
    }

    #! Returns the maximum total RESP array elements per response (0 = no limit)
    int getMaxArrayElements() {
        return max_array_elements;
    }

    #! Creates the Redis client from a URL
    /** @param url the Redis URL in the format: redis://[username:password@]host[:port][/db]
                   or rediss://... for TLS connections
        @param do_connect if True (the default), connect immediately

        @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
            the network cannot create the client; a client that the host created and lent connects for the code that
            it is lent to (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    constructor(string url, bool do_connect = True) [dom=NETWORK] {
        parseUrl(url);
        if (do_connect) {
            connect();
        }
    }

    #! Destructor - ensures the connection is closed
    destructor() {
        disconnect();
    }

    #! Parses a Redis URL
    private parseUrl(string url) {
        @assert(url.val(), "URL cannot be empty");
        # Parse URL: redis://[username:password@]host[:port][/db]
        hash<UrlInfo> url_info = parse_url(url);
        if (exists url_info.username) {
            url_info.username = decode_url_userinfo(url_info.username, False, "REDIS-URL-ERROR");
        }
        if (exists url_info.password) {
            url_info.password = decode_url_userinfo(url_info.password, True, "REDIS-URL-ERROR");
        }

        if (url_info.protocol) {
            string proto = url_info.protocol.lwr();
            if (proto == "rediss") {
                tls = True;
            } else if (proto != "redis") {
                # the scheme is given only if it is one: it can hold the password of a URL without one (qore#8912)
                throw "REDIS-URL-ERROR", sprintf("invalid Redis URL protocol: %y (expected 'redis' or 'rediss')",
                    get_masked_url_scheme(url_info.protocol));
            }
        }

        if (url_info.host) {
            host = url_info.host;
        }
        if (url_info.port) {
            port = url_info.port;
        }
        if (url_info.username) {
            username = url_info.username;
        }
        if (url_info.password) {
            password = url_info.password;
        }
        if (url_info.path && url_info.path != "/") {
            string path = url_info.path;
            if (path[0] == "/") {
                path = path.substr(1);
            }
            if (path.val()) {
                db = path.toInt();
            }
        }
    }

    #! Sets the verification of the server in TLS connections made afterwards
    /** @param verify @ref True "True": verify the certificate chain and the host name of the server;
        @ref False "False": do not verify the server; @ref nothing: the process-wide TLS verification mode applies
        (see set_global_tls_verify_mode()), which verifies the server by default
    */
    setSslVerifyCert(*bool verify) {
        ssl_verify_cert = verify;
    }

    #! Returns the verification setting of the server in TLS connections
    /** @return @ref True "True" if the server is verified, @ref False "False" if not, or @ref nothing if the
        process-wide TLS verification mode applies
    */
    *bool getSslVerifyCert() {
        return ssl_verify_cert;
    }

    #! Connects to the Redis server
    /** Establishes a connection to the Redis server and performs authentication
        and database selection if configured.

        @throw REDIS-CONNECT-ERROR if the connection fails
        @throw REDIS-AUTH-ERROR if authentication fails
    */
    connect() {
        if (connected) {
            return;
        }

        @debug(logDebug("RedisClient: connecting to %s:%d", get_masked_host(host) ?? "", port));

        # an explicit TLS verification setting; without one, the process-wide mode applies (qore#8721)
        if (exists ssl_verify_cert) {
            sock.setSslVerifyMode(ssl_verify_cert ? SSL_VERIFY_PEER : SSL_VERIFY_NONE);
        } else {
            sock.resetSslVerifyMode();
        }
        # the server is verified against the given CA certificates only (qore#8969)
        sock.setSslTrustStore(ca_trust_store);

        string target = sprintf("%s:%d", host, port);
        try {
            if (tls) {
                sock.connect(target, connect_timeout);
                sock.upgradeClientToSSL(connect_timeout);
            } else {
                sock.connect(target, connect_timeout);
            }
        } catch (hash<ExceptionInfo> ex) {
            try {
                sock.close();
            } catch () {
            }
            # a host that can hold credentials is masked: the compatibility reading of a URL can take text of its
            # user information for the host (qore#8827)
            throw "REDIS-CONNECT-ERROR", sprintf("failed to connect to Redis server at %s:%d: %s: %s",
                get_masked_host(host) ?? "", port, ex.err, ex.desc);
        }

        if (sock.setSendTimeout(io_timeout) < 0) {
            int err = errno();
            try {
                sock.close();
            } catch () {
            }
            throw "REDIS-CONNECT-ERROR", sprintf("failed to set send timeout for option 'timeout' (%y): %s",
                io_timeout, strerror(err));
        }
        if (sock.setRecvTimeout(io_timeout) < 0) {
            int err = errno();
            try {
                sock.close();
            } catch () {
            }
            throw "REDIS-CONNECT-ERROR", sprintf("failed to set receive timeout for option 'timeout' (%y): %s",
                io_timeout, strerror(err));
        }

        connected = True;
        @debug(logDebug("RedisClient: connected to %s:%d", get_masked_host(host) ?? "", port));

        # Authenticate if password is provided
        if (password) {
            authenticate();
        }

        # Select database if not default
        if (db != 0) {
            selectDb(db);
        }
    }

    #! Disconnects from the Redis server
    disconnect() {
        if (connected) {
            try {
                sock.close();
            } catch () {
                # Ignore errors on close
            }
            connected = False;
            @debug(logDebug("RedisClient: disconnected from %s:%d", get_masked_host(host) ?? "", port));
        }
    }

    #! Returns True if connected to the Redis server
    bool isConnected() {
        return connected;
    }

    #! Authenticates with the Redis server
    private authenticate() {
        try {
            auto result;
            if (username) {
                # Redis 6.0+ ACL authentication
                result = command("AUTH", username, password);
            } else {
                # Legacy password-only authentication
                result = command("AUTH", password);
            }
            @debug(logDebug("RedisClient: authentication successful"));
        } catch (hash<ExceptionInfo> ex) {
            disconnect();
            throw "REDIS-AUTH-ERROR", sprintf("Redis authentication failed: %s", ex.desc);
        }
    }

    #! Selects the given database
    private selectDb(int database) {
        @assert(database >= 0, "invalid database number: %d", database);
        try {
            command("SELECT", database);
            @debug(logDebug("RedisClient: selected database %d", database));
        } catch (hash<ExceptionInfo> ex) {
            disconnect();
            throw "REDIS-SELECT-ERROR", sprintf("failed to select Redis database %d: %s", database, ex.desc);
        }
    }

    #! Sends a PING command to test the connection
    /** @return "PONG" if the server is reachable
    */
    string ping() {
        return command("PING");
    }

    #! Executes a Redis command
    /** @param cmd the command name (e.g., "SET", "GET", "HGET")
        @param ... additional arguments for the command

        @return the result of the command

        @throw REDIS-ERROR if the command fails
        @throw REDIS-NOT-CONNECTED if not connected to the server
    */
    auto command(string cmd) {
        return commandWithArgs(cmd, argv);
    }

    #! Executes a Redis command with an argument list
    /** @param cmd the command name
        @param args list of arguments for the command

        @return the result of the command

        @throw REDIS-ERROR if the command fails
        @throw REDIS-NOT-CONNECTED if not connected to the server
    */
    auto commandWithArgs(string cmd, softlist<auto> args) {
        @assert(cmd.val(), "command name cannot be empty");
        if (!connected) {
            throw "REDIS-NOT-CONNECTED", "not connected to Redis server; call connect() first";
        }

        # Build command array
        list<auto> cmdlist = (cmd,) + args;

        # Encode and send
        string encoded = encodeRESP(cmdlist);
        # only the command name: its arguments can be credentials (AUTH, HELLO ... AUTH) or secret values (qore#9180)
        @debug(logTrace("RedisClient: sending command: %y (%d argument%s)", cmd, args.size(),
            args.size() == 1 ? "" : "s"));
        timeout recv_timeout = getCommandReadTimeout(cmd, args);
        auto result;
        try {
            sock.send(encoded, io_timeout);
            # Read and decode response
            RedisResponseState state();
            result = decodeRESP(recv_timeout, state);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "REDIS-ERROR") {
                disconnect();
            }
            rethrow;
        }
        # only the type of the response: it can be a secret value (qore#9180)
        @debug(logTrace("RedisClient: received response of type %y", result.type()));
        return result;
    }

    #! Sends multiple commands in a pipeline
    /** @param commands a list of command lists, where each command list contains
        the command name followed by its arguments

        @return a list of results, one for each command

        @throw REDIS-ERROR if any command fails; the error of the first command that failed is raised after the
        replies to all commands have been read
        @throw REDIS-NOT-CONNECTED if not connected to the server
        @throw REDIS-RESPONSE-TOO-LARGE if the combined pipeline responses exceed \c max_response_size or
        \c max_array_elements, or any response exceeds \c max_array_depth (with \c pipeline(), \c max_response_size
        and \c max_array_elements count all answers of the pipeline together)

        @par Example
        @code{.py}
        list<auto> results = client.pipeline((
            ("SET", "key1", "value1"),
            ("SET", "key2", "value2"),
            ("GET", "key1"),
            ("GET", "key2"),
        ));
        @endcode
    */
    list<auto> pipeline(list<list<auto>> commands) {
        @assert(commands.val(), "pipeline commands cannot be empty");
        if (!connected) {
            throw "REDIS-NOT-CONNECTED", "not connected to Redis server; call connect() first";
        }

        # Encode all commands
        string encoded = "";
        foreach list<auto> cmdlist in (commands) {
            @assert(cmdlist.val() && cmdlist[0].val(), "each pipeline command must have a command name");
            encoded += encodeRESP(cmdlist);
        }

        @debug(logTrace("RedisClient: pipeline sending %d commands", commands.size()));
        try {
            sock.send(encoded, io_timeout);
        } catch () {
            disconnect();
            rethrow;
        }

        # read one reply for each command; an error reply is raised after all replies have been read, so that the
        # connection stays in step with the server
        list<auto> results = ();
        *hash<ExceptionInfo> error;
        RedisResponseState state();
        for (int i = 0; i < commands.size(); ++i) {
            list<auto> cmdlist = commands[i];
            timeout recv_timeout = getCommandReadTimeout(string(cmdlist[0]),
                cmdlist.size() > 1 ? cmdlist[1..] : ());
            try {
                push results, decodeRESP(recv_timeout, state);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "REDIS-ERROR") {
                    disconnect();
                    rethrow;
                }
                if (!error) {
                    error = ex;
                }
                push results, NOTHING;
            }
        }
        if (error) {
            throw error.err, error.desc, error.arg;
        }

        return results;
    }

    #! Computes the effective read timeout for a Redis command
    /** Blocking commands add their own server-side wait time on top of \c io_timeout, or use no timeout (-1) when
        waiting indefinitely (wait time 0).
    */
    private timeout getCommandReadTimeout(string cmd, list<auto> args) {
        if (io_timeout <= 0) {
            return io_timeout;
        }
        string ucmd = cmd.upr();
        switch (ucmd) {
            case "BLPOP":
            case "BRPOP":
            case "BLMOVE":
            case "BRPOPLPUSH":
            case "BZPOPMIN":
            case "BZPOPMAX":
                if (args.size() >= 2) {
                    return addBlockingSeconds(args.last());
                }
                break;

            case "BLMPOP":
            case "BZMPOP":
                if (args.size() >= 1) {
                    return addBlockingSeconds(args[0]);
                }
                break;

            case "WAIT":
                if (args.size() >= 2) {
                    return addBlockingMs(args[1]);
                }
                break;

            case "WAITAOF":
                if (args.size() >= 3) {
                    return addBlockingMs(args[2]);
                }
                break;

            case "XREAD":
            case "XREADGROUP": {
                int i = 0;
                if (ucmd == "XREADGROUP" && args.size() >= 3 && string(args[0]).upr() == "GROUP") {
                    # Skip GROUP <group> <consumer> so group/consumer names are not parsed as options
                    i = 3;
                }
                for (; i < args.size(); ++i) {
                    string tok = string(args[i]).upr();
                    if (tok == "STREAMS") {
                        break;
                    }
                    if (tok == "COUNT") {
                        ++i;
                        continue;
                    }
                    if (tok == "BLOCK" && i + 1 < args.size()) {
                        return addBlockingMs(args[i + 1]);
                    }
                }
                break;
            }
        }
        return io_timeout;
    }

    #! Adds a blocking command's wait time in seconds to io_timeout (0 = indefinite -> -1)
    private timeout addBlockingSeconds(auto arg) {
        float secs;
        int tc = arg.typeCode();
        if (tc == NT_INT || tc == NT_FLOAT || tc == NT_NUMBER) {
            secs = float(arg);
        } else if (tc == NT_STRING) {
            if (!isRedisNonNegativeFloat(arg)) {
                return io_timeout;
            }
            secs = arg.toFloat();
        } else {
            return io_timeout;
        }
        if (secs.nanp() || secs.infp() || secs < 0.0) {
            return io_timeout;
        }
        if (secs == 0.0) {
            return -1;
        }
        return io_timeout + int(ceil(secs * 1000.0));
    }

    #! Returns True if s is a non-negative decimal/scientific number accepted by Redis
    private static bool isRedisNonNegativeFloat(string s) {
        int len = s.size();
        if (!len) {
            return False;
        }
        int i = 0;
        if (s[i] == "+") {
            ++i;
        }
        bool saw_digit = False;
        bool saw_dot = False;
        while (i < len) {
            string ch = s[i];
            if (ch >= "0" && ch <= "9") {
                saw_digit = True;
                ++i;
            } else if (ch == "." && !saw_dot) {
                saw_dot = True;
                ++i;
            } else {
                break;
            }
        }
        if (!saw_digit) {
            return False;
        }
        if (i < len && (s[i] == "e" || s[i] == "E")) {
            ++i;
            if (i < len && (s[i] == "+" || s[i] == "-")) {
                ++i;
            }
            bool saw_exp_digit = False;
            while (i < len && s[i] >= "0" && s[i] <= "9") {
                saw_exp_digit = True;
                ++i;
            }
            if (!saw_exp_digit) {
                return False;
            }
        }
        return i == len;
    }

    #! Adds a blocking command's wait time in milliseconds to io_timeout (0 = indefinite -> -1)
    private timeout addBlockingMs(auto arg) {
        int ms;
        int tc = arg.typeCode();
        if (tc == NT_INT) {
            ms = arg;
        } else if (tc == NT_STRING) {
            int len = arg.size();
            if (!len) {
                return io_timeout;
            }
            for (int i = 0; i < len; ++i) {
                if (arg[i] < "0" || arg[i] > "9") {
                    return io_timeout;
                }
            }
            ms = arg.toInt();
        } else {
            return io_timeout;
        }
        if (ms < 0) {
            return io_timeout;
        }
        if (ms == 0) {
            return -1;
        }
        return io_timeout + ms;
    }

    #! Encodes a command as RESP protocol
    /** @param cmdlist the command and its arguments as a list

        @return the RESP-encoded command string
    */
    private string encodeRESP(list<auto> cmdlist) {
        # Commands are sent as arrays of bulk strings
        string result = sprintf("*%d%s", cmdlist.size(), CRLF);
        foreach auto arg in (cmdlist) {
            result += encodeBulkString(arg);
        }
        return result;
    }

    #! Encodes a value as a RESP bulk string
    private string encodeBulkString(auto value) {
        if (!exists value) {
            return "$-1" + CRLF;
        }
        string str = string(value);
        return sprintf("$%d%s%s%s", str.size(), CRLF, str, CRLF);
    }

    #! Decodes a RESP response from the socket
    /** @param recv_timeout read timeout in milliseconds (-1 for no limit)
        @param state the counters of the current response, which are checked against the limits

        @return the decoded value (string, int, list, or NOTHING for null)

        @throw REDIS-ERROR if the server returns an error
        @throw REDIS-PROTOCOL-ERROR if the response is malformed
        @throw REDIS-RESPONSE-TOO-LARGE if the response exceeds max_response_size, max_array_depth, or
        max_array_elements
    */
    private auto decodeRESP(timeout recv_timeout, RedisResponseState state) {
        # Read the type byte
        string line = readLine(recv_timeout, state);
        if (!line.val()) {
            throw "REDIS-PROTOCOL-ERROR", "empty response from Redis server";
        }

        string type = line[0];
        string data = line.size() > 1 ? line.substr(1) : "";

        switch (type) {
            case "+":
                # Simple string
                return data;

            case "-":
                # Error
                throw "REDIS-ERROR", data;

            case ":":
                # Integer
                return data.toInt();

            case "$":
                # Bulk string
                return readBulkString(data.toInt(), recv_timeout, state);

            case "*":
                # Array
                return readArray(data.toInt(), recv_timeout, state);

            default:
                throw "REDIS-PROTOCOL-ERROR", sprintf("unknown RESP type byte: %y", type);
        }
    }

    #! Reads a line from the socket (terminated by CRLF)
    private string readLine(timeout recv_timeout, RedisResponseState state) {
        string line = "";
        # the maximum can be lowered while a response is read
        int max_size = max_response_size;
        int limit = max_size > 0 ? max(max_size - state.bytes, 0) : -1;
        while (True) {
            string byte = sock.recv(1, recv_timeout);
            if (!byte.val()) {
                throw "REDIS-PROTOCOL-ERROR", "unexpected end of data while reading line";
            }
            if (byte == "\r") {
                # Expect \n next
                string next = sock.recv(1, recv_timeout);
                if (next != "\n") {
                    throw "REDIS-PROTOCOL-ERROR", "expected LF after CR in RESP protocol";
                }
                break;
            }
            if (limit >= 0 && line.size() >= limit) {
                throw "REDIS-RESPONSE-TOO-LARGE", sprintf("Redis response exceeds maximum response size of %d bytes "
                    "(max_response_size)", max_size);
            }
            line += byte;
        }
        if (limit >= 0) {
            state.bytes += line.size();
        }
        return line;
    }

    #! Reads a bulk string of the given length
    private *string readBulkString(int length, timeout recv_timeout, RedisResponseState state) {
        if (length < 0) {
            # Null bulk string
            return NOTHING;
        }
        # Check the stated length before allocating or reading from the socket
        # the maximum can be lowered while a response is read
        int max_size = max_response_size;
        if (max_size > 0) {
            if (length > max_size || state.bytes > max_size - length) {
                throw "REDIS-RESPONSE-TOO-LARGE", sprintf("Redis bulk string of %d bytes exceeds maximum response size "
                    "of %d bytes (max_response_size)", length, max_size);
            }
            state.bytes += length;
        }
        if (length == 0) {
            # Empty string - still need to read CRLF
            sock.recv(2, recv_timeout);  # Read and discard CRLF
            return "";
        }
        string data;
        if (length <= ReadChunkSize) {
            data = sock.recv(length, recv_timeout);
            if (data.size() < length) {
                int remaining = length - data.size();
                while (remaining > 0) {
                    string chunk = sock.recv(remaining, recv_timeout);
                    if (!chunk.val()) {
                        throw "REDIS-PROTOCOL-ERROR", sprintf("unexpected end of data while reading bulk string (%d of "
                            "%d bytes remaining)", remaining, length);
                    }
                    data += chunk;
                    remaining -= chunk.size();
                }
            }
        } else {
            # Read in bounded chunks so a server-stated length never reserves memory before the bytes arrive,
            # even when max_response_size is 0 (no limit)
            data = "";
            int remaining = length;
            while (remaining > 0) {
                int to_read = remaining > ReadChunkSize ? ReadChunkSize : remaining;
                string chunk = sock.recv(to_read, recv_timeout);
                if (!chunk.val()) {
                    throw "REDIS-PROTOCOL-ERROR", sprintf("unexpected end of data while reading bulk string (%d of %d "
                        "bytes remaining)", remaining, length);
                }
                data += chunk;
                remaining -= chunk.size();
            }
        }
        # Read trailing CRLF
        sock.recv(2, recv_timeout);
        return data;
    }

    #! Reads an array of the given length
    /** Each element is one entry of the list returned, also a null or an array element.  An error element is raised
        after all elements have been read, so that the connection stays in step with the server.
    */
    private *list<auto> readArray(int length, timeout recv_timeout, RedisResponseState state) {
        if (length < 0) {
            # Null array
            return NOTHING;
        }
        if (max_array_depth > 0) {
            ++state.depth;
            if (state.depth > max_array_depth) {
                --state.depth;
                throw "REDIS-RESPONSE-TOO-LARGE", sprintf("Redis array nesting depth %d exceeds maximum array depth of "
                    "%d (max_array_depth)", state.depth + 1, max_array_depth);
            }
        }
        on_exit if (max_array_depth > 0) {
            --state.depth;
        }
        if (max_array_elements > 0) {
            if (length > max_array_elements || state.elems > max_array_elements - length) {
                throw "REDIS-RESPONSE-TOO-LARGE", sprintf("Redis array of %d elements exceeds maximum array element "
                    "limit of %d (max_array_elements)", length, max_array_elements);
            }
            state.elems += length;
        }
        list<auto> result = ();
        *hash<ExceptionInfo> error;
        for (int i = 0; i < length; ++i) {
            try {
                push result, decodeRESP(recv_timeout, state);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "REDIS-ERROR") {
                    rethrow;
                }
                if (!error) {
                    error = ex;
                }
                push result, NOTHING;
            }
        }
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        return result;
    }

    #! Returns the host
    string getHost() {
        return host;
    }

    #! Returns the port
    int getPort() {
        return port;
    }

    #! Returns the database number
    int getDb() {
        return db;
    }

    #! Returns whether TLS is enabled
    bool isTls() {
        return tls;
    }

    #! Returns a safe URL for logging (without password)
    /** A host that can hold credentials (see get_masked_host()) is given as \c "<masked>": the compatibility reading
        of a URL can take text of its user information, with a password, for the host (qore#9640)
    */
    string getSafeURL() {
        string proto = tls ? "rediss" : "redis";
        string result = sprintf("%s://", proto);
        if (username) {
            result += encode_url(username, True) + "@";
        }
        # an IPv6 address literal is given in brackets (qore#8645)
        # a host that can hold credentials is masked (qore#9640)
        string url_host = get_masked_host(host) ?? "";
        result += sprintf("%s:%d", url_host == "<masked>" ? url_host : format_safe_url_host(host), port);
        if (db != 0) {
            result += sprintf("/%d", db);
        }
        return result;
    }

    #! Logs a debug message
    private logDebug(string fmt, ...) {
        logArgs(LoggerLevel::DEBUG, fmt, argv);
    }

    #! Logs a trace message
    private logTrace(string fmt, ...) {
        logArgs(LoggerLevel::TRACE, fmt, argv);
    }
}
#! Internal per-response decode state for RedisClient
class RedisResponseState {
    public {
        int bytes = 0;
        int elems = 0;
        int depth = 0;
    }
}
}
