# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FtpClientDataProvider class definition

/* FtpClientDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the FtpClientDataProvider module
public namespace FtpClientDataProvider {
#! Generic FTP server app name
public const AppName = "FTP";

#! The FTP client data provider class, provides API classes as children
public class FtpClientDataProvider inherits AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "FtpClientDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_records": False,
            "children_can_support_observers": False,
        };

        #! Constructor arguments
        const ConstructorOptions = {
            "max_response_body_size": <DataProviderOptionInfo>{
                "display_name": "Maximum response body size",
                "short_desc": "Sets the maximum size of a file or a listing received into memory",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "The maximum size in bytes of a file or a directory listing that is received into memory; "
                    "if the server sends more, the transfer fails; `0` or no value means no limit",
            },
            "ssl_ca_cert_data": <DataProviderOptionInfo>{
                "display_name": "CA certificate data",
                "short_desc": "CA certificate data that the server is verified against",
                "type": AbstractDataProviderTypeMap."data",
                "desc": "One or more CA certificates in PEM format (string), or one CA certificate in DER format "
                    "(binary); if set, the certificate of an `ftps` server is verified against these CA "
                    "certificates instead of the default CA certificates of the system; with `ssl_ca_file`, "
                    "against the certificates of both; an empty value counts as not set",
            },
            "ssl_ca_file": <DataProviderOptionInfo>{
                "display_name": "CA certificate file",
                "short_desc": "A file with the CA certificates that the server is verified against",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The location of a file with one or more CA certificates in PEM format; if set, the "
                    "certificate of an `ftps` server is verified against these CA certificates instead of the "
                    "default CA certificates of the system; an empty value counts as not set",
            },
            "ssl_verify_cert": <DataProviderOptionInfo>{
                "display_name": "SSL verify certificate",
                "short_desc": "If true then the server certificate will be verified",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `true`, the certificate chain and the host name of an `ftps` server are verified; if "
                    "`false`, the server is not verified; if not set, the server is verified if CA certificates are "
                    "given, and otherwise the process-wide TLS verification mode applies, which verifies the server "
                    "by default",
            },
            "timeout": <DataProviderOptionInfo>{
                "display_name": "I/O timeout",
                "short_desc": "The maximum time an individual I/O operation can take in milliseconds",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Transfer timeout to use in milliseconds",
            },
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to connect to",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "A URL for an FTP or FTPS connection; must use an `ftp://` or `ftps://` scheme",
                "required": True,
            },
        };

        FtpClient ftp;
    }

    private {
        #! The options with CA certificates
        const CaOptions = ("ssl_ca_cert_data", "ssl_ca_file");

        const ChildMap = {
            "create-file": Class::forName("FtpClientDataProvider::FtpClientCreateFileDataProvider"),
            "create-file-location": Class::forName("FtpClientDataProvider::FtpClientCreateFileLocationDataProvider"),
            "delete": Class::forName("FtpClientDataProvider::FtpClientDeleteDataProvider"),
            "get-file": Class::forName("FtpClientDataProvider::FtpClientGetFileDataProvider"),
            "get-file-location": Class::forName("FtpClientDataProvider::FtpClientGetFileLocationDataProvider"),
            "list": Class::forName("FtpClientDataProvider::FtpClientListDataProvider"),
            "mkdir": Class::forName("FtpClientDataProvider::FtpClientMkdirDataProvider"),
            "move": Class::forName("FtpClientDataProvider::FtpClientMoveDataProvider"),
            "stat": Class::forName("FtpClientDataProvider::FtpClientStatDataProvider"),
        };
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # a borrower of the provider changes its public members only with data: the client is used for all users
        SandboxManager::restrictBorrowedMemberChanges(self);
        checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        ftp = getFtpClientConnection(options);
    }

    #! Creates the object from an FTP connection
    constructor(FtpClient ftp) {
        # a borrower of the provider changes its public members only with data: the client is used for all users
        SandboxManager::restrictBorrowedMemberChanges(self);
        self.ftp = ftp;
    }

    #! Returns the data provider name
    string getName() {
        return "ftp";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Data provider for FTP servers";
    }

    #! Return data provider summary info
    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    #! Returns an FTP connection from constructor options
    /** @param options the constructor options; the CA certificates of \c ssl_ca_file and \c ssl_ca_cert_data turn the
        verification of the server on unless \c ssl_verify_cert is @ref False "False"

        @throw CONSTRUCTOR-ERROR \c ssl_ca_file or \c ssl_ca_cert_data gives no valid CA certificates; see
        @ref HttpClientIo::http_client_ca_trust_store() "http_client_ca_trust_store()"
        @throw PERMISSION-DENIED the calling code may not read the location in \c ssl_ca_file
        @throw ENV-SUBSTITUTION-ERROR \c ssl_ca_file has a reference to an environment variable, and the calling code
        gets no environment variables
    */
    static FtpClient getFtpClientConnection(hash<auto> options) {
        if (options.ssl_ca_file.val()) {
            # the file is the caller's input
            EnvReferenceProof::readLocation(options.ssl_ca_file, nothing sub (string location) {
                FileLocationHandler::checkCallerLocation(location);
            });
        }
        *SSLTrustStore store = http_client_ca_trust_store(options{CaOptions}, "CONSTRUCTOR-ERROR");
        FtpClient ftp(options.url);
        if (store) {
            ftp.setSslTrustStore(store);
        }
        if (exists options.ssl_verify_cert) {
            ftp.setSslVerifyCert(options.ssl_verify_cert);
        } else if (store) {
            ftp.setSslVerifyCert(True);
        }
        if (options."timeout") {
            ftp.setTimeout(options."timeout");
        }
        if (options.max_response_body_size) {
            ftp.setMaxResponseBodySize(options.max_response_body_size);
        }
        return ftp;
    }

    #! Returns the path based on the FtpClient's base path
    static string getPath(FtpClient ftp, string path1) {
        path1 =~ s/^\/+//;
        return ftp.path + "/" + path1;
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class child_class = ChildMap{name};
        if (!child_class) {
            return;
        }
        # the variable always has a type, so that the call is resolved when this code is parsed (qore#9939); the class is
        # always one that this module names
        Class cls = child_class;
        return cls.newObject(ftp);
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
