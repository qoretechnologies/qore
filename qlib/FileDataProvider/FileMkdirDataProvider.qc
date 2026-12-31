# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FileDataProvider module definition

/** FileMkdirDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! The File mkdir data provider class
public class FileMkdirDataProvider inherits FileDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "mkdir",
            "desc": "File mkdir data provider; creates a directory given a path as an argument",
            "type": "FileMkdirDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = new FileMkdirRequestDataType();

        #! Response type
        const ResponseType = FileMkdirResponseDataType;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : FileDataProviderBase(options) {
    }

    #! Creates the object from the arguments
    constructor(*string root, *bool lock, *bool readonly) : FileDataProviderBase(root, lock, readonly) {
    }

    #! Returns the data provider name
    string getName() {
        return "mkdir";
    }

    #! Makes a request and returns the response
    /** @param req the request info
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # the paths are the caller's input (qore#7806)
        checkCallerFileAccess();
        string given = req.path;
        if (isConfined()) {
            checkPath(\req.path, new FileProviderKey());
        }
        checkReadOnly("mkdir");

        # the directories created must be under the root directory, also if the path changes after it was checked
        # (qore#7821)
        bool exclusive = req.exclusive ?? False;
        bool created = runConfined(bool sub () {
            return FileMkdirDataProvider::makeDir(req.path, req.mode, exclusive);
        }, given);
        return {
            # relative to the root directory for code restricted from external information (qore#7954)
            "path": getResponsePath(req.path, given),
            "created": created,
        };
    }

    #! Creates the directory of a request and its missing parent directories
    /** The directory itself is created atomically (qore#8069): of concurrent requests for the same directory, only
        one creates it

        @param path the path of the directory
        @param mode the mode of the directories created
        @param exclusive if True, the directory must not exist

        @return True if the directory was created, False if it existed already

        @throw PATH-EXISTS-ERROR \a exclusive is True and the directory exists
        @throw DIR-CREATE-FAILURE the directory or a parent directory cannot be created, or a file that is not a
        directory exists at the path
    */
    private:internal static bool makeDir(string path, int mode, bool exclusive) {
        # a trailing directory separator names the same directory
        while (path.length() > 1 && path[-1] == DirSep) {
            path = path.substr(0, path.length() - 1);
        }
        # an existing directory is not created (also the root directory of a provider, whose parent directory a
        # confined request may not reach); a directory created after this check is found by mkdir_ex() below
        if (is_dir(path)) {
            if (exclusive) {
                throw "PATH-EXISTS-ERROR", sprintf("directory %y already exists", path), Err::EEXIST;
            }
            return False;
        }
        string parent = dirname(path);
        if (parent != path && parent != "." && !is_dir(parent)) {
            mkdir_ex(parent, mode, True);
        }
        try {
            mkdir_ex(path, mode);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DIR-CREATE-FAILURE" || ex.arg != Err::EEXIST) {
                rethrow;
            }
            if (exclusive) {
                throw "PATH-EXISTS-ERROR", sprintf("directory %y already exists", path), Err::EEXIST;
            }
            if (!is_dir(path)) {
                rethrow;
            }
            return False;
        }
        return True;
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
