# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MemcachedClient class definition

/* MemcachedClient.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! The main MemcachedDataProvider namespace
public namespace MemcachedDataProvider {
#! Memcached binary protocol client
/** Implements the memcached binary protocol over a TCP socket connection.

    @see https://github.com/memcached/memcached/wiki/BinaryProtocolRevamped
*/
public class MemcachedClient {
    public {
        #! Binary protocol magic bytes
        const MAGIC_REQUEST = 0x80;
        const MAGIC_RESPONSE = 0x81;

        #! Binary protocol opcodes
        const OP_GET = 0x00;
        const OP_SET = 0x01;
        const OP_ADD = 0x02;
        const OP_REPLACE = 0x03;
        const OP_DELETE = 0x04;
        const OP_INCREMENT = 0x05;
        const OP_DECREMENT = 0x06;
        const OP_QUIT = 0x07;
        const OP_FLUSH = 0x08;
        const OP_GETQ = 0x09;
        const OP_NOOP = 0x0a;
        const OP_VERSION = 0x0b;
        const OP_GETK = 0x0c;
        const OP_GETKQ = 0x0d;
        const OP_APPEND = 0x0e;
        const OP_PREPEND = 0x0f;
        const OP_STAT = 0x10;
        const OP_SETQ = 0x11;
        const OP_ADDQ = 0x12;
        const OP_REPLACEQ = 0x13;
        const OP_DELETEQ = 0x14;
        const OP_INCREMENTQ = 0x15;
        const OP_DECREMENTQ = 0x16;
        const OP_QUITQ = 0x17;
        const OP_FLUSHQ = 0x18;
        const OP_APPENDQ = 0x19;
        const OP_PREPENDQ = 0x1a;
        const OP_VERBOSITY = 0x1b;
        const OP_TOUCH = 0x1c;
        const OP_GAT = 0x1d;
        const OP_GATQ = 0x1e;
        const OP_GATK = 0x23;
        const OP_GATKQ = 0x24;

        #! Response status codes
        const STATUS_OK = 0x0000;
        const STATUS_KEY_NOT_FOUND = 0x0001;
        const STATUS_KEY_EXISTS = 0x0002;
        const STATUS_VALUE_TOO_LARGE = 0x0003;
        const STATUS_INVALID_ARGUMENTS = 0x0004;
        const STATUS_ITEM_NOT_STORED = 0x0005;
        const STATUS_INCR_DECR_NON_NUMERIC = 0x0006;
        const STATUS_VBUCKET_ERROR = 0x0007;
        const STATUS_AUTH_ERROR = 0x0008;
        const STATUS_AUTH_CONTINUE = 0x0009;
        const STATUS_UNKNOWN_COMMAND = 0x0081;
        const STATUS_OUT_OF_MEMORY = 0x0082;
        const STATUS_NOT_SUPPORTED = 0x0083;
        const STATUS_INTERNAL_ERROR = 0x0084;
        const STATUS_BUSY = 0x0085;
        const STATUS_TEMP_FAILURE = 0x0086;

        #! Status code to string mapping
        const StatusMap = {
            STATUS_OK: "OK",
            STATUS_KEY_NOT_FOUND: "NOT_FOUND",
            STATUS_KEY_EXISTS: "EXISTS",
            STATUS_VALUE_TOO_LARGE: "VALUE_TOO_LARGE",
            STATUS_INVALID_ARGUMENTS: "INVALID_ARGUMENTS",
            STATUS_ITEM_NOT_STORED: "NOT_STORED",
            STATUS_INCR_DECR_NON_NUMERIC: "NON_NUMERIC",
            STATUS_VBUCKET_ERROR: "VBUCKET_ERROR",
            STATUS_AUTH_ERROR: "AUTH_ERROR",
            STATUS_AUTH_CONTINUE: "AUTH_CONTINUE",
            STATUS_UNKNOWN_COMMAND: "UNKNOWN_COMMAND",
            STATUS_OUT_OF_MEMORY: "OUT_OF_MEMORY",
            STATUS_NOT_SUPPORTED: "NOT_SUPPORTED",
            STATUS_INTERNAL_ERROR: "INTERNAL_ERROR",
            STATUS_BUSY: "BUSY",
            STATUS_TEMP_FAILURE: "TEMP_FAILURE",
        };

        #! Maximum key length
        const MAX_KEY_LENGTH = 250;

        #! Default port
        const DEFAULT_PORT = 11211;

        #! Default maximum response size in bytes (0 = no limit)
        const DefaultMaxResponseSize = 0;

        #! Chunk size used when reading response bodies so a stated length never pre-allocates before data arrives
        const ReadChunkSize = 65536;
    }

    private {
        #! Socket for memcached communication
        Socket sock();

        #! Mutex for thread safety
        Mutex m();

        #! Connection parameters
        string host;
        int port;
        timeout connect_timeout = 30s;
        timeout io_timeout = 15s;

        #! SSL/TLS mode
        bool ssl = False;

        #! The TLS verification setting; NOTHING = the process-wide TLS verification mode applies (qore#8721)
        *bool ssl_verify_cert;

        #! The trust store of the CA certificates that verify the server; NOTHING = the system's CA certificates (qore#8969)
        *SSLTrustStore ca_trust_store;

        #! Connected flag
        bool connected = False;

        #! Opaque counter for binary protocol
        int opaque = 0;

        #! Maximum response size in bytes (0 = no limit)
        int max_response_size = DefaultMaxResponseSize;

        #! The highest maximum response size in bytes (0 = any); it is only ever lowered (qore#10305)
        int max_response_size_limit = 0;
    }

    #! Creates the client with the given options
    /** @param opts a hash with the following keys:
        - \c url: (string) URL in the format memcached://host:port or memcacheds://host:port for SSL
        - \c host: (string) hostname or IP address (alternative to url)
        - \c port: (int) port number (default: 11211)
        - \c connect_timeout: (timeout) connection timeout (default: 30s)
        - \c io_timeout: (timeout) I/O timeout (default: 15s)
        - \c ssl: (bool) use SSL/TLS (default: False)
        - \c ssl_verify_cert: (bool) @ref True "True": verify the certificate chain and the host name of the server
          in TLS connections; @ref False "False": do not verify the server; if not given, the process-wide TLS
          verification mode applies (see set_global_tls_verify_mode()), which verifies the server by default, and
          the CA certificates of \c ssl_ca_file or \c ssl_ca_cert_data turn the verification on
        - \c ssl_ca_cert_data: (string or binary) CA certificates in PEM format, or one in DER format, that the server
          is verified against instead of the CA certificates of the system; an empty value counts as not set (see
          @ref ConnectionProvider::AbstractConnection::getCaTrustStore() "AbstractConnection::getCaTrustStore()")
        - \c ssl_ca_file: (string) a location of a file with CA certificates in PEM format, read when the client is
          created, that the server is verified against instead of the CA certificates of the system; an empty value
          counts as not set; with \c ssl_ca_cert_data, the server is verified against the certificates of both
        - \c max_response_size: (int) maximum response body size in bytes (default: 0 = no limit; for multi-get and
          stats, counts the cumulative total across all responses)

        @throw MEMCACHED-OPTION-ERROR the \c ssl_verify_cert option is not a boolean, or the \c ssl_ca_file or
        \c ssl_ca_cert_data option is invalid (not a string, or it holds no certificate in PEM format, a private key
        or a malformed certificate), or \c max_response_size is negative
        @throw FILE-OPEN2-ERROR (or another error of the read) the location of the \c ssl_ca_file option cannot be read

        @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
            the network cannot create the client; a client that the host created and lent connects for the code that
            it is lent to (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    constructor(hash<auto> opts) [dom=NETWORK] {
        if (opts.url) {
            hash<UrlInfo> url_info = parse_url(opts.url);
            host = url_info.host;
            port = url_info.port ?? DEFAULT_PORT;
            ssl = url_info.protocol == "memcacheds";
        } else {
            host = opts.host ?? "localhost";
            port = opts.port ?? DEFAULT_PORT;
            ssl = opts.ssl ?? False;
        }
        if (opts.connect_timeout) {
            connect_timeout = opts.connect_timeout;
        }
        if (opts.io_timeout) {
            io_timeout = opts.io_timeout;
        }
        if (exists opts.ssl_verify_cert) {
            if (opts.ssl_verify_cert.typeCode() != NT_BOOLEAN) {
                throw "MEMCACHED-OPTION-ERROR", sprintf("the ssl_verify_cert option must be a boolean; got type %y",
                    opts.ssl_verify_cert.type());
            }
            ssl_verify_cert = opts.ssl_verify_cert;
        }
        # the CA certificates that verify the server, the only trust of the client (qore#8969); a trust store turns the
        # verification on unless ssl_verify_cert is False, as for the HTTP clients
        ca_trust_store = ConnectionProvider::AbstractConnection::getCaTrustStore(opts, "MEMCACHED-OPTION-ERROR");
        if (ca_trust_store && !exists ssl_verify_cert) {
            ssl_verify_cert = True;
        }
        if (exists ssl_verify_cert) {
            sock.setSslVerifyMode(ssl_verify_cert ? SSL_VERIFY_PEER : SSL_VERIFY_NONE);
        }
        if (ca_trust_store) {
            sock.setSslTrustStore(ca_trust_store);
        }
        if (exists opts.max_response_size) {
            max_response_size = checkMaxResponseSize(opts.max_response_size);
        }
    }

    #! Validates the max_response_size option
    private static int checkMaxResponseSize(auto val) {
        if (val.typeCode() != NT_INT || val < 0) {
            throw "MEMCACHED-OPTION-ERROR", sprintf("the max_response_size option must be a non-negative integer; "
                "got %s", val.typeCode() == NT_INT ? sprintf("%d", val) : sprintf("type %y", val.type()));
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
        AutoLock al(m);
        max_response_size = getLimitedResponseSize(checkMaxResponseSize(max_size));
    }

    #! Lowers the highest maximum response size that the client can have
    /** After this call, setMaxResponseSize() with a higher value, or with 0 (no limit), sets the limit given here; a
        maximum response size that is higher now, or not set, is lowered at once.  A limit is only ever lowered: a call
        with a higher value than the current limit changes nothing, and there is no way to raise or remove a limit.

        The code that made a client can use this to keep its bound when it gives the client to other code.  Every code
        that has the client can lower the limit, for all users of the client.

        @param limit the limit in bytes, which must be positive

        @throw MEMCACHED-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseSizeLimit()

        @since MemcachedDataProvider 1.8
    */
    limitMaxResponseSize(int limit) {
        if (limit <= 0) {
            throw "MEMCACHED-OPTION-ERROR", sprintf("the limit of the maximum response size must be positive; got %d",
                limit);
        }
        AutoLock al(m);
        if (!max_response_size_limit || limit < max_response_size_limit) {
            max_response_size_limit = limit;
        }
        max_response_size = getLimitedResponseSize(max_response_size);
    }

    #! Returns the highest maximum response size that the client can have; 0 means any
    /** @since MemcachedDataProvider 1.8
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

    #! Returns the verification setting of the server in TLS connections
    /** @return @ref True "True" if the server is verified, @ref False "False" if not, or @ref nothing if the
        process-wide TLS verification mode applies (see set_global_tls_verify_mode())
    */
    *bool getSslVerifyCert() {
        return ssl_verify_cert;
    }

    #! Destructor - closes connection
    destructor() {
        disconnect();
    }

    #! Returns the host
    string getHost() {
        return host;
    }

    #! Returns the port
    int getPort() {
        return port;
    }

    #! Returns a safe URL for display (no credentials)
    string getSafeURL() {
        # an IPv6 address literal is given in brackets (qore#8645); a host that can hold credentials is masked (see
        # get_masked_host(); qore#9640)
        string url_host = get_masked_host(host) ?? "";
        return sprintf("%s://%s:%d", ssl ? "memcacheds" : "memcached",
            url_host == "<masked>" ? url_host : format_safe_url_host(host), port);
    }

    #! Connects to the memcached server
    connect() {
        AutoLock al(m);
        if (connected) {
            return;
        }
        sock.connect(sprintf("%s:%d", host, port), connect_timeout);
        on_error {
            try {
                sock.close();
            } catch () {
            }
        }
        if (ssl) {
            sock.upgradeClientToSSL();
        }
        if (sock.setRecvTimeout(io_timeout) < 0) {
            int err = errno();
            throw "MEMCACHED-CONNECT-ERROR", sprintf("failed to set receive timeout for option 'io_timeout' (%y): %s",
                io_timeout, strerror(err));
        }
        if (sock.setSendTimeout(io_timeout) < 0) {
            int err = errno();
            throw "MEMCACHED-CONNECT-ERROR", sprintf("failed to set send timeout for option 'io_timeout' (%y): %s",
                io_timeout, strerror(err));
        }
        connected = True;
    }

    #! Disconnects from the server
    disconnect() {
        AutoLock al(m);
        disconnectLocked();
    }

    #! Closes the socket and clears the connected flag (caller must hold m)
    private disconnectLocked() {
        if (!connected) {
            return;
        }
        try {
            sock.close();
        } catch () {
            # ignore errors on close
        }
        connected = False;
    }

    #! Returns True if connected
    bool isConnected() {
        return connected;
    }

    #! Store a value (set operation)
    /** @param key the key to store
        @param value the value to store
        @param flags optional flags (32-bit unsigned int)
        @param exptime expiration time in seconds (0 = never expire)
        @return a hash with: stored (bool), status (string), cas (int)
    */
    hash<auto> set(string key, data value, int flags = 0, int exptime = 0) {
        return doStorage(OP_SET, key, value, flags, exptime);
    }

    #! Store a value only if key doesn't exist (add operation)
    hash<auto> add(string key, data value, int flags = 0, int exptime = 0) {
        return doStorage(OP_ADD, key, value, flags, exptime);
    }

    #! Store a value only if key exists (replace operation)
    hash<auto> replace(string key, data value, int flags = 0, int exptime = 0) {
        return doStorage(OP_REPLACE, key, value, flags, exptime);
    }

    #! Append data to existing value
    hash<auto> append(string key, data value) {
        return doAppendPrepend(OP_APPEND, key, value);
    }

    #! Prepend data to existing value
    hash<auto> prepend(string key, data value) {
        return doAppendPrepend(OP_PREPEND, key, value);
    }

    #! Compare and swap - store only if CAS token matches
    hash<auto> cas(string key, data value, int cas_token, int flags = 0, int exptime = 0) {
        return doStorage(OP_SET, key, value, flags, exptime, cas_token);
    }

    #! Get a value by key
    /** @param key the key to retrieve
        @return a hash with: found (bool), key (string), value (data), flags (int), cas (int)
    */
    hash<auto> get(string key) {
        return doGet(OP_GET, key);
    }

    #! Get a value with CAS token
    hash<auto> gets(string key) {
        return doGet(OP_GET, key);
    }

    #! Get and touch (update expiration)
    hash<auto> gat(string key, int exptime) {
        return doGat(OP_GAT, key, exptime);
    }

    #! Get and touch with CAS token
    hash<auto> gats(string key, int exptime) {
        return doGat(OP_GAT, key, exptime);
    }

    #! Get multiple keys at once
    /** @param key_list list of keys to retrieve
        @return a hash with: items (list of hash), found (int), missing (int)
    */
    hash<auto> multiGet(list<string> key_list) {
        validateKeyList(key_list);
        AutoLock al(m);
        ensureConnected();

        list<hash<auto>> items = ();
        int found = 0;
        int missing = 0;

        # Send quiet get requests for all but the last key
        for (int i = 0; i < key_list.size() - 1; i++) {
            sendRequest(OP_GETKQ, key_list[i]);
        }
        # Send normal get for the last key to trigger response
        if (key_list.size() > 0) {
            sendRequest(OP_GETK, key_list[key_list.size() - 1]);
        }

        # Read all responses, tracking cumulative body bytes and response count
        int total_bytes = 0;
        int responses_read = 0;
        while (True) {
            hash<auto> resp = readResponse(\total_bytes);
            if (++responses_read > key_list.size()) {
                disconnectLocked();
                throw "MEMCACHED-PROTOCOL-ERROR", sprintf("received more multi-get responses (%d) than requested "
                    "keys (%d)", responses_read, key_list.size());
            }
            if (resp.opcode == OP_GETK || resp.opcode == OP_GETKQ) {
                if (resp.status == STATUS_OK) {
                    push items, {
                        "key": resp.key,
                        "value": resp.value,
                        "flags": resp.flags,
                        "cas": resp.cas,
                        "found": True,
                    };
                    found++;
                }
            }
            # Last response received
            if (resp.opcode == OP_GETK) {
                break;
            }
        }
        missing = key_list.size() - found;

        return {
            "items": items,
            "found": found,
            "missing": missing,
        };
    }

    #! Delete a key
    /** @param key the key to delete
        @return a hash with: deleted (bool), status (string)
    */
    hash<auto> del(string key) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        sendRequest(OP_DELETE, key);
        hash<auto> resp = readResponse();

        return {
            "deleted": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    #! Increment a numeric value
    /** @param key the key to increment
        @param delta the amount to increment by
        @param initial initial value if key doesn't exist (optional)
        @param exptime expiration time for new keys (optional)
        @return a hash with: success (bool), value (int), status (string)
    */
    hash<auto> incr(string key, int delta = 1, *int initial, int exptime = 0) {
        return doIncrDecr(OP_INCREMENT, key, delta, initial, exptime);
    }

    #! Decrement a numeric value
    hash<auto> decr(string key, int delta = 1, *int initial, int exptime = 0) {
        return doIncrDecr(OP_DECREMENT, key, delta, initial, exptime);
    }

    #! Touch - update expiration time
    /** @param key the key to touch
        @param exptime new expiration time
        @return a hash with: touched (bool), status (string)
    */
    hash<auto> touch(string key, int exptime) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        # Build extras: 4 bytes exptime
        binary extras = binary();
        extras += encodeInt32(exptime);

        sendRequestWithExtras(OP_TOUCH, key, NOTHING, extras);
        hash<auto> resp = readResponse();

        return {
            "touched": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    #! Flush all cached data
    /** @param delay optional delay in seconds before flushing
        @return a hash with: flushed (bool), status (string)
    */
    hash<auto> flushAll(int delay = 0) {
        AutoLock al(m);
        ensureConnected();

        binary extras = binary();
        if (delay > 0) {
            extras += encodeInt32(delay);
        }

        sendRequestWithExtras(OP_FLUSH, NOTHING, NOTHING, extras);
        hash<auto> resp = readResponse();

        return {
            "flushed": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    #! Get server version
    /** @return a hash with: version (string)
    */
    hash<auto> version() {
        AutoLock al(m);
        ensureConnected();

        sendRequest(OP_VERSION);
        hash<auto> resp = readResponse();

        return {
            "version": resp.status == STATUS_OK ? resp.value.toString() : NOTHING,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    #! Set verbosity level
    /** @param level verbosity level (0-2)
        @return a hash with: success (bool), status (string)
    */
    hash<auto> verbosity(int level) {
        AutoLock al(m);
        ensureConnected();

        binary extras = encodeInt32(level);
        sendRequestWithExtras(OP_VERBOSITY, NOTHING, NOTHING, extras);
        hash<auto> resp = readResponse();

        return {
            "success": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    #! Get server statistics
    /** @param type optional stat type: NOTHING for general, "items", "slabs", "sizes"
        @return a hash with statistics

        @throw MEMCACHED-KEY-ERROR \a type contains a NUL character or is longer than 250 bytes
        @throw MEMCACHED-PROTOCOL-ERROR the server sent a statistic name with a NUL character, which cannot be a
        key of the result; the remaining statistics are read first, so that the connection can still be used
    */
    hash<auto> stats(*string type) {
        if (exists type) {
            validateStatType(type);
        }
        AutoLock al(m);
        ensureConnected();

        sendRequest(OP_STAT, type);

        hash<auto> result = {};
        *string bad_name;
        int total_bytes = 0;
        while (True) {
            hash<auto> resp = readResponse(\total_bytes);
            if (resp.status != STATUS_OK) {
                break;
            }
            # Empty key signals end of stats
            if (!resp.key) {
                break;
            }
            # a statistic name is a key of the result, which cannot contain a NUL character; the statistics that
            # follow are still read, so that their responses are not taken as the responses to a later request
            if (resp.key.contains(chr(0))) {
                if (!exists bad_name) {
                    bad_name = resp.key;
                }
                continue;
            }
            result{resp.key} = resp.value.toString();
        }

        if (exists bad_name) {
            throw "MEMCACHED-PROTOCOL-ERROR", sprintf("the server sent the statistic name \"%s\", which contains a "
                "NUL character", Qore::replace(bad_name, chr(0), "\\x00"));
        }

        return result;
    }

    #! Quit - close connection gracefully
    quit() {
        {
            AutoLock al(m);
            if (!connected) {
                return;
            }
            try {
                sendRequest(OP_QUIT);
            } catch () {
                # ignore errors
            }
        }
        disconnect();
    }

    private validateKey(string key) {
        if (key.empty()) {
            throw "MEMCACHED-KEY-ERROR", "Key cannot be empty";
        }
        # the key is sent and limited in bytes, not characters
        if (key.size() > MAX_KEY_LENGTH) {
            throw "MEMCACHED-KEY-ERROR", sprintf("Key length %d exceeds maximum of %d bytes",
                key.size(), MAX_KEY_LENGTH);
        }
        # Check for invalid characters (spaces, newlines, control chars)
        if (key =~ /[\x00-\x20\x7f]/) {
            throw "MEMCACHED-KEY-ERROR", "Key contains invalid characters (spaces or control characters)";
        }
    }

    #! Validates a statistics group name, which is sent as the key of the request
    private static validateStatType(string type) {
        # a group name with a NUL character names no group
        if (type.contains(chr(0))) {
            throw "MEMCACHED-KEY-ERROR", sprintf("statistics group name \"%s\" contains a NUL character",
                Qore::replace(type, chr(0), "\\x00"));
        }
        if (type.size() > MAX_KEY_LENGTH) {
            throw "MEMCACHED-KEY-ERROR", sprintf("statistics group name length %d exceeds maximum of %d bytes",
                type.size(), MAX_KEY_LENGTH);
        }
    }

    private validateKeyList(list<string> key_list) {
        if (key_list.empty()) {
            throw "MEMCACHED-KEY-ERROR", "Key list cannot be empty";
        }
        map validateKey($1), key_list;
    }

    private ensureConnected() {
        if (!connected) {
            throw "MEMCACHED-CONNECTION-ERROR", "Not connected to memcached server";
        }
    }

    private hash<auto> doStorage(int opcode, string key, data value, int flags, int exptime, *int cas_token) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        binary val = value.typeCode() == NT_BINARY ? value : binary(value.toString());

        # Build extras: 4 bytes flags + 4 bytes exptime
        binary extras = binary();
        extras += encodeInt32(flags);
        extras += encodeInt32(exptime);

        sendRequestWithExtras(opcode, key, val, extras, cas_token);
        hash<auto> resp = readResponse();

        return {
            "stored": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
            "cas": resp.cas,
        };
    }

    #! Perform append/prepend operation (no extras in binary protocol)
    private hash<auto> doAppendPrepend(int opcode, string key, data value) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        binary val = value.typeCode() == NT_BINARY ? value : binary(value.toString());

        # Append/prepend don't use extras - just key and value
        sendRequestWithExtras(opcode, key, val, NOTHING);
        hash<auto> resp = readResponse();

        return {
            "stored": resp.status == STATUS_OK,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
            "cas": resp.cas,
        };
    }

    private hash<auto> doGet(int opcode, string key) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        sendRequest(opcode, key);
        hash<auto> resp = readResponse();

        if (resp.status == STATUS_OK) {
            return {
                "found": True,
                "key": key,
                "value": resp.value,
                "flags": resp.flags,
                "cas": resp.cas,
            };
        }
        return {
            "found": False,
            "key": key,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    private hash<auto> doGat(int opcode, string key, int exptime) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        # Build extras: 4 bytes exptime
        binary extras = encodeInt32(exptime);

        sendRequestWithExtras(opcode, key, NOTHING, extras);
        hash<auto> resp = readResponse();

        if (resp.status == STATUS_OK) {
            return {
                "found": True,
                "key": key,
                "value": resp.value,
                "flags": resp.flags,
                "cas": resp.cas,
            };
        }
        return {
            "found": False,
            "key": key,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    private hash<auto> doIncrDecr(int opcode, string key, int delta, *int initial, int exptime) {
        validateKey(key);
        AutoLock al(m);
        ensureConnected();

        # Build extras: 8 bytes delta + 8 bytes initial + 4 bytes exptime
        binary extras = binary();
        extras += encodeInt64(delta);
        extras += encodeInt64(initial ?? 0);
        # If initial is not provided, use max exptime to signal "don't create"
        extras += encodeInt32(exists initial ? exptime : 0xffffffff);

        sendRequestWithExtras(opcode, key, NOTHING, extras);
        hash<auto> resp = readResponse();

        if (resp.status == STATUS_OK) {
            # Response value is 8-byte big-endian integer
            int result_value = decodeInt64(resp.value);
            return {
                "success": True,
                "value": result_value,
                "status": "OK",
            };
        }
        return {
            "success": False,
            "status": StatusMap{resp.status} ?? "UNKNOWN",
        };
    }

    private sendRequest(int opcode, *string key, *binary value) {
        sendRequestWithExtras(opcode, key, value, NOTHING);
    }

    private sendRequestWithExtras(int opcode, *string key, *binary value, *binary extras, *int cas_token) {
        # the key length is the number of bytes sent; a length in characters would make the server read the bytes
        # of a key with multibyte characters past the end of the key, and the end of the request as a new request
        int key_len = key ? key.size() : 0;
        int extras_len = extras ? extras.size() : 0;
        int value_len = value ? value.size() : 0;
        int total_body = key_len + extras_len + value_len;

        # Build 24-byte header
        binary header = binary();
        header += chr(MAGIC_REQUEST);      # Magic
        header += chr(opcode);             # Opcode
        header += encodeInt16(key_len);    # Key length
        header += chr(extras_len);         # Extras length
        header += chr(0);                  # Data type (raw bytes)
        header += encodeInt16(0);          # vbucket id / reserved
        header += encodeInt32(total_body); # Total body length
        header += encodeInt32(++opaque);   # Opaque
        header += encodeInt64(cas_token ?? 0); # CAS

        # Build full request
        binary request = header;
        if (extras) {
            request += extras;
        }
        if (key) {
            request += binary(key);
        }
        if (value) {
            request += value;
        }

        try {
            sock.send(request, io_timeout);
        } catch () {
            disconnectLocked();
            rethrow;
        }
    }

    #! Reads a binary protocol response packet
    /** @throw MEMCACHED-RESPONSE-TOO-LARGE the response body or cumulative multi-get/stats total exceeds
        \c max_response_size; the client disconnects so the connection is not reused
    */
    private hash<auto> readResponse(*reference<int> total_bytes) {
        # Read 24-byte header
        binary header;
        try {
            header = sock.recvBinary(24, io_timeout);
            if (header.size() != 24) {
                throw "MEMCACHED-PROTOCOL-ERROR", "Incomplete response header";
            }
        } catch () {
            disconnectLocked();
            rethrow;
        }

        # Binary indexing returns integers directly, no need for ord()
        int magic = header[0];
        if (magic != MAGIC_RESPONSE) {
            disconnectLocked();
            throw "MEMCACHED-PROTOCOL-ERROR", sprintf("Invalid response magic: 0x%02x", magic);
        }

        int resp_opcode = header[1];
        int key_len = decodeInt16(header.substr(2, 2));
        int extras_len = header[4];
        # int data_type = header[5];
        int status = decodeInt16(header.substr(6, 2));
        int total_body = decodeInt32(header.substr(8, 4));
        # int resp_opaque = decodeInt32(header.substr(12, 4));
        int cas = decodeInt64(header.substr(16, 8));

        # Check the stated body length (and cumulative multi-response total) before allocating or reading the body
        int cumulative = exists total_bytes ? total_bytes + total_body : total_body;
        if (max_response_size > 0 && (total_body > max_response_size || cumulative > max_response_size)) {
            disconnectLocked();
            throw "MEMCACHED-RESPONSE-TOO-LARGE", sprintf("Memcached response body of %d bytes (cumulative %d bytes) "
                "exceeds maximum response size of %d bytes (max_response_size)", total_body, cumulative,
                max_response_size);
        }
        if (exists total_bytes) {
            total_bytes = cumulative;
        }

        # Read body if present
        *binary extras;
        *string key;
        *binary value;

        # the extras and the key are parts of the body; the body is read first, so that the next response is read
        # from where this one ends
        bool bad_lengths = (extras_len + key_len) > total_body;

        *binary body;
        if (total_body > 0) {
            # Read in bounded chunks so a stated 32-bit body length never reserves memory before the bytes arrive,
            # even when max_response_size is 0 (no limit)
            try {
                body = binary();
                int remaining = total_body;
                while (remaining > 0) {
                    int to_read = remaining > ReadChunkSize ? ReadChunkSize : remaining;
                    binary chunk = sock.recvBinary(to_read, io_timeout);
                    if (chunk.size() != to_read) {
                        throw "MEMCACHED-PROTOCOL-ERROR", "Incomplete response body";
                    }
                    body += chunk;
                    remaining -= chunk.size();
                }
            } catch () {
                disconnectLocked();
                rethrow;
            }
        }
        if (bad_lengths) {
            throw "MEMCACHED-PROTOCOL-ERROR", sprintf("the response has an extras length of %d bytes and a key length "
                "of %d bytes, which do not fit in its body of %d bytes", extras_len, key_len, total_body);
        }

        if (body) {
            int offset = 0;
            if (extras_len > 0) {
                extras = body.substr(offset, extras_len);
                offset += extras_len;
            }
            if (key_len > 0) {
                key = body.substr(offset, key_len).toString();
                offset += key_len;
            }
            int value_len = total_body - extras_len - key_len;
            if (value_len > 0) {
                value = body.substr(offset, value_len);
            }
        }

        # Parse flags from extras for GET responses
        int flags = 0;
        if (extras && extras.size() >= 4) {
            flags = decodeInt32(extras.substr(0, 4));
        }

        return {
            "opcode": resp_opcode,
            "status": status,
            "cas": cas,
            "key": key,
            "value": value,
            "flags": flags,
        };
    }

    #! Encode a 16-bit integer in big-endian format
    private binary encodeInt16(int val) {
        return binary(chr((val >> 8) & 0xff) + chr(val & 0xff));
    }

    #! Encode a 32-bit integer in big-endian format
    private binary encodeInt32(int val) {
        return binary(chr((val >> 24) & 0xff) + chr((val >> 16) & 0xff) +
                      chr((val >> 8) & 0xff) + chr(val & 0xff));
    }

    #! Encode a 64-bit integer in big-endian format
    private binary encodeInt64(int val) {
        return binary(chr((val >> 56) & 0xff) + chr((val >> 48) & 0xff) +
                      chr((val >> 40) & 0xff) + chr((val >> 32) & 0xff) +
                      chr((val >> 24) & 0xff) + chr((val >> 16) & 0xff) +
                      chr((val >> 8) & 0xff) + chr(val & 0xff));
    }

    #! Decode a 16-bit integer from big-endian format
    private int decodeInt16(binary data) {
        # Binary indexing returns integers directly
        return (data[0] << 8) | data[1];
    }

    #! Decode a 32-bit integer from big-endian format
    private int decodeInt32(binary data) {
        return (data[0] << 24) | (data[1] << 16) |
               (data[2] << 8) | data[3];
    }

    #! Decode a 64-bit integer from big-endian format
    private int decodeInt64(binary data) {
        return (data[0] << 56) | (data[1] << 48) |
               (data[2] << 40) | (data[3] << 32) |
               (data[4] << 24) | (data[5] << 16) |
               (data[6] << 8) | data[7];
    }
}
}
