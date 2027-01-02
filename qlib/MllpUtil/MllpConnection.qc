# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file MllpConnection.qc ConnectionProvider support for MLLP

/*  MllpConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace MllpUtil {
    #! ConnectionProvider connection object for MLLP endpoints
    /**
        The \c ssl_verify_cert connection option sets the verification of the server in TLS connections:
        @ref True "True": the certificate chain and the host name of the server are verified; @ref False "False": the
        server is not verified; if it is not set, the process-wide TLS verification mode applies (see
        @ref Qore::set_global_tls_verify_mode() "set_global_tls_verify_mode()"), which verifies the server by default.
        The option is given to the client only when it is set
        (<a href="https://github.com/qoretechnologies/qore/issues/8744">issue 8744</a>)

        The \c ssl_ca_file and \c ssl_ca_cert_data connection options give the CA certificates that the server is
        verified against instead of the CA certificates of the system: a location of a file in PEM format
        (processed like \c ssl_cert_path of @ref ConnectionProvider::HttpConnection "HttpConnection", also with
        environment variables substituted), and PEM or DER data; an empty value counts as not set, and with both
        options the server is verified against the certificates of both.  The client verifies the server against
        them only, and they turn the verification on unless \c ssl_verify_cert is @ref False "False"; the
        verification of the host name is not changed (qore#8969)
    */
    public class MllpConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
        #! The connection's clients connect to a network host (qore#6981)
        private final int getConnectionDomainsImpl() {
            return DOM_NETWORK;
        }

        public {
            #! Connection entry info
            const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("MllpUtil",
            "MllpConnection", "en", <ConnectionSchemeInfo>{
                "display_name": "MLLP connection",
                "short_desc": "A connection to an MLLP endpoint",
                "desc": "A TCP or TLS connection to an MLLP endpoint for HL7 v2 message exchange",
                "cls": Class::forName("MllpConnection"),
                "schemes": {
                    "mllp": True,
                    "mllps": True,
                },
                "options": {
                    "connect_timeout": <ConnectionOptionInfo>{
                        "display_name": "Connect timeout",
                        "short_desc": "The connect timeout in milliseconds",
                        "type": "timeout",
                        "desc": "The connection timeout to use in milliseconds (default: 30 seconds)",
                        "default_value": 30000,
                    },
                    "timeout": <ConnectionOptionInfo>{
                        "display_name": "I/O timeout",
                        "short_desc": "The read/write timeout in milliseconds",
                        "type": "timeout",
                        "desc": "The socket read/write timeout to use in milliseconds (default: 30 seconds)",
                        "default_value": 30000,
                    },
                    "max_frame_size": <ConnectionOptionInfo>{
                        "display_name": "Maximum frame size",
                        "short_desc": "The maximum inbound MLLP payload size in bytes",
                        "type": "int",
                        "desc": "Rejects inbound MLLP frames larger than this byte count",
                        "default_value": DefaultMaxFrameSize,
                    },
                    "encoding": <ConnectionOptionInfo>{
                        "display_name": "Payload encoding",
                        "short_desc": "The HL7 payload character encoding",
                        "type": "string",
                        "desc": "The character encoding used to decode and encode HL7 payloads",
                        "default_value": "UTF-8",
                    },
                    # the CA certificates that verify the server, in a file or in the option itself (qore#8969)
                    "ssl_ca_cert_data": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_cert_data,
                    "ssl_ca_file": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_file,
                    # no default value: without it, the process-wide TLS verification mode applies (qore#8744)
                    "ssl_verify_cert": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_verify_cert,
                },
            });
        }

        #! Creates the MLLP connection object
        constructor(string name, string description, string url, hash attributes = {}, hash options = {})
                : AbstractConnectionWithInfo(name, description, url, attributes, options) {
            # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
            AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        }

        #! Creates the MLLP connection object
        constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
            # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
            AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        }

        #! returns \c "mllp"
        string getType() {
            return "mllp";
        }

        #! Returns @ref nothing: the client refuses the size 0 (see AbstractConnection::getClientLimits(); qore#10305)
        private *int getZeroSizeMeaningImpl(string option) {
            return NOTHING;
        }

        #! returns an @ref MllpUtil::MllpClient "MllpClient" object
        private MllpClient getImpl(bool connect = True, *hash<auto> rtopts) {
            hash<auto> client_opts = bindEnvReferences(opts) + (rtopts ?? {}) + {
                "url": url,
                "no_connect": !connect,
            };
            return new MllpClient(client_opts);
        }

        #! Returns the ConnectionSchemeInfo hash for this object
        private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
            return ConnectionScheme;
        }

        #! Returns @ref True "True": the clients replace the environment variable references in the file locations
        private bool keepsEnvReferences() {
            return True;
        }
    }
}
