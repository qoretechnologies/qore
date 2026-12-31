# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SharePointFileLocationHandler class definition

/* SharePointFileLocationHandler.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SharePointDataProvider module
public namespace SharePointDataProvider {
#! Native file location handler for Microsoft SharePoint document libraries
/** Returned by \c OneDriveRestClient::SharePointRestConnection::getFileLocationHandler().
    Inherits @ref OneDriveDataProvider::OneDriveFileLocationHandler "OneDriveFileLocationHandler" and routes
    streaming downloads and 320 KiB-aligned upload sessions to a SharePoint document library (\c "drives/{drive-id}").
*/
public class SharePointFileLocationHandler inherits OneDriveDataProvider::OneDriveFileLocationHandler {
    public {
        #! SharePoint drive selection options
        const DriveOpts = {
            "container": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the SharePoint document library drive ID; when omitted, \c drive_id or the first path "
                    "segment of the location is used",
            },
            "drive_id": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "alias for \c container: the SharePoint document library drive ID",
            },
        };

        #! Read options accepted by this handler
        const ReadLocationOpts = OneDriveDataProvider::OneDriveFileLocationHandler::ReadLocationOpts + DriveOpts;

        #! Write options accepted by this handler (item_id is not accepted for writes)
        const WriteLocationOpts = OneDriveDataProvider::OneDriveFileLocationHandler::WriteLocationOpts + DriveOpts;

        #! All options documented on this handler
        const LocationOpts = ReadLocationOpts + WriteLocationOpts;
    }

    #! Creates the handler from a SharePoint/Graph REST client
    constructor(RestClientIo::RestClientIo rest) : OneDriveFileLocationHandler(rest) {
    }

    #! Resolves the SharePoint document library drive ID and item path/ID
    private hash<auto> resolveTarget(string location, *hash<auto> opts) {
        *string drive = opts.container ?? opts.drive_id;
        string item_path = location;
        if (!drive.val()) {
            string loc = location;
            if (loc.val() && loc[0] == "/") {
                splice loc, 0, 1;
            }
            int slash = loc.find("/");
            if (opts.item_id.val()) {
                if (!loc.val() || slash >= 0) {
                    throw "SHAREPOINT-DRIVE-ERROR", sprintf("SharePoint location %y with item_id must supply "
                        "'container'/'drive_id' or a bare drive ID as the location", location);
                }
                drive = loc;
                item_path = "";
            } else {
                if (slash <= 0 || slash == loc.length() - 1) {
                    throw "SHAREPOINT-DRIVE-ERROR", sprintf("SharePoint location %y must be '<drive-id>/<path>' "
                        "or specify the 'container' (or 'drive_id') option", location);
                }
                drive = loc.substr(0, slash);
                item_path = loc.substr(slash + 1);
            }
        }
        return {
            "drive_base": "drives/" + SharePointDataProviderBase::getDrivePathSegment(drive),
            "path": item_path,
            "item_id": opts.item_id,
        };
    }

    #! Gets supported read options
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return ReadLocationOpts;
    }

    #! Gets supported write options
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return WriteLocationOpts;
    }
}
}
