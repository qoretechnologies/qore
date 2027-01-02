# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FtpClientDataProvider module definition

/* FtpClientGetFileLocationDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! The FTP client get file location data provider class
public class FtpClientGetFileLocationDataProvider inherits AbstractDataProvider {
    public {
        #! FTP connection
        FtpClient ftp;

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "get-file-location",
            "desc": "FTP get file data provider; gets a file in the given location",
            "type": "FtpClientGetFileLocationDataProvider",
            "constructor_options": FtpClientDataProvider::ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = new FtpClientGetFileLocationRequestDataType();

        #! Response type
        const ResponseType = new FtpClientPathDataType();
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
        return "get-file-location";
    }

    #! Makes a request and returns the response
    /** @param req the request info
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # the location is the caller's input: refused before anything is written or transferred (qore#7806)
        FileLocationHandler::checkCallerLocation(req.location, False);
        string path = FtpClientDataProvider::getPath(ftp, req.path);
        OutputStreamWrapper stream = FileLocationHandler::getOutputStreamForLocation(req.location);
        # the target must not get a part of the file as a complete file (qore#9760)
        on_error {
            stream.cancel($1);
        }
        ftp.get(remote_path: path, output_stream: stream);
        stream.close();
        stream.waitForIo();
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
        return ResponseType;
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

public class FtpClientGetFileLocationRequestDataType inherits HashDataType {
    public {
        #! Field descriptions
        const Fields = FtpClientGetFileRequestDataType::Fields + {
            "location": {
                "display_name": "Location",
                "short_desc": "Target location for the file",
                "desc": "Target location for the file",
                "type": AbstractDataProviderTypeMap."string",
                "example_value": "file:///tmp/my-file-location.txt",
            },
        };
    }

    constructor() : HashDataType("FtpClientGetFileLocationRequest") {
        addQoreFields(Fields);
    }
}
}
