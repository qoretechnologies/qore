# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FtpClientDataProvider module definition

/** FtpClientDeleteDataProvider.qc Copyright 2023 - 2024 Qore Technologies, s.r.o.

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
#! The FTP client delete data provider class
public class FtpClientDeleteDataProvider inherits AbstractDataProvider {
    public {
        #! FTP connection
        FtpClient ftp;

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete",
            "desc": "FTP delete data provider; deletes files on a remote FTP server given the path "
               "as an argument",
            "type": "FtpClientDeleteDataProvider",
            "constructor_options": FtpClientDataProvider::ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = FtpClientPathDataType;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # a borrower of the provider changes its public members only with data: the client is used for all users
        SandboxManager::restrictBorrowedMemberChanges(self);
        checkOptions("CONSTRUCTOR-ERROR", FtpClientDataProvider::ConstructorOptions, options);
        ftp = FtpClientDataProvider::getFtpClientConnection(options);
    }

    #! Creates the object from an FTP connection
    constructor(FtpClient ftp) {
        # a borrower of the provider changes its public members only with data: the client is used for all users
        SandboxManager::restrictBorrowedMemberChanges(self);
        self.ftp = ftp;
    }

    #! Returns the data provider name
    string getName() {
        return "delete";
    }

    #! Makes a request and returns the response
    /** @param req the request info
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string path = FtpClientDataProvider::getPath(ftp, req.path);
        # use FtpClient::size() so TYPE I (binary mode) is set before SIZE (RFC 3659 section 4; issue #9356)
        bool is_550 = False;
        try {
            ftp.size(path);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "FTP-SIZE-ERROR" && ftp.isConnected()) {
                string prefix = sprintf("cannot get the size of '%s': ", path);
                *string reply = ex.desc.startsWith(prefix) ? ex.desc.substr(prefix.size()) : NOTHING;
                *list<*string> rm = exists reply
                    ? (reply =~ x/^(\d{3})(?:[-\s]+(.*))?$/s)
                    : (ex.desc =~ x/^cannot get the size of '.*?': (\d{3})(?:[-\s]+(.*))?$/s);
                if (rm && rm[0] == "550") {
                    is_550 = True;
                } else {
                    rethrow;
                }
            } else {
                rethrow;
            }
        }
        if (is_550) {
            on_error rethrow "DELETE-ERROR", sprintf("%y: cannot delete path: %s", path, $1.desc);
            try {
                ftp.cwd(path: path);
            } catch (hash<ExceptionInfo> ex) {
                ftp.del(remote_path: path);
                return {
                    "path": path,
                };
            }
            # check if it's a directory
            ftp.rmdir(remote_path: path);
        } else {
            ftp.del(remote_path: path);
        }
        return {
            "path": path,
        };
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        return RequestType;
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
