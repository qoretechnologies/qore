# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FileDataProvider module definition

/** FileCreateDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the FileDataProvider module
public namespace FileDataProvider {
#! The create file data provider class
public class FileCreateDataProvider inherits FileDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create",
            "desc": "Create file data provider; creates a file in the given location",
            "type": "FileCreateDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = new FileCreateRequestDataType();

        #! Response type
        const ResponseType = FilePathDataType;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : FileDataProviderBase(options) {
    }

    #! Creates the object from the arguments
    constructor(*string root, *bool lock, *bool readonly) : FileDataProviderBase(root, lock, readonly) {
    }

    #! Returns the data provider name
    string getName() {
        return "create";
    }

    #! Makes a request and returns the response
    /** @param req the request info
        @param request_options the request options after processing by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # the paths are the caller's input (qore#7806)
        checkCallerFileAccess();
        string given = req.path;
        if (isConfined()) {
            checkPath(\req.path, new FileProviderKey());
        }
        checkReadOnly("create");

        # the file created must be under the root directory, also if the path changes after it was checked
        # (qore#7821)
        bool exclusive = req.exclusive ?? False;
        runConfined(sub () {
            FileCreateDataProvider::createFile(req.path, req."data", req.mode, exclusive);
        }, given);
        return {
            # relative to the root directory for code restricted from external information (qore#7954)
            "path": getResponsePath(req.path, given),
        };
    }

    #! Creates the file of a request
    /** @param path the path of the file
        @param data the data of the file
        @param mode the mode of a new file
        @param exclusive if True, the file is created with @ref FsUtil::create_file_no_replace()
        "create_file_no_replace()": it appears at the path only complete, and an existing file is never replaced,
        also one created concurrently (qore#8069)

        @throw PATH-EXISTS-ERROR \a exclusive is True and the file exists
    */
    private:internal static createFile(string path, data data, int mode, bool exclusive) {
        if (!exclusive) {
            File f();
            f.open2(path, O_CREAT | O_TRUNC | O_WRONLY, mode);
            f.write(data);
            return;
        }
        # the file is written to a temporary file that is renamed to the path without replacing a file when it is
        # complete: if it cannot be written, only the temporary file is removed, never a file that another process
        # created at the path in the meantime; in a directory where the caller's policy allows creating but not
        # deleting files, it is written to an unnamed file that is linked to the path (qore#8259)
        try {
            create_file_no_replace(path, sub (File nf) { nf.write(data); }, mode);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "PATH-EXISTS-ERROR") {
                throw "PATH-EXISTS-ERROR", sprintf("file %y already exists", path), Err::EEXIST;
            }
            rethrow;
        }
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
}
