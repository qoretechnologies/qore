# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SharePointDataProvider module definition

/** SharePointEventDataProviders.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Common base for the SharePoint watch providers, which all follow a Graph delta feed
/** A delta feed hands back an opaque cursor - a delta link - that resumes exactly where the last
    read stopped.  That is what makes these events an improvement on the TypeScript app they
    replace, which polled the list newest-first and reconciled against the IDs it had already seen:
    a delta feed reports deletes and moves, which that approach cannot see at all, and it does not
    re-read the whole head of the list on every tick.
*/
public class SharePointWatchDataProviderBase inherits SharePointDataProviderBase,
        DataProvider::AbstractWatchDataProviderBase {
    private {
        #! Delta link for tracking changes
        *string delta_link;

        #! Flag to track first poll (seed cursor without firing events)
        bool first_poll = True;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointDataProviderBase(rest, options),
              AbstractWatchDataProviderBase(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
    }

    #! Creates the object from constructor options
    /** @param options the options
        @param con_opts the descriptions of the options that the provider accepts; if not given, then
        @ref SharePointDataProviderBase::ConstructorOptions (since %SharePointDataProvider 1.5)
    */
    constructor(*hash<auto> options, *hash<string, hash<DataProviderOptionInfo>> con_opts)
            : SharePointDataProviderBase(options, con_opts),
              AbstractWatchDataProviderBase(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
    }

    #! The Graph delta feed returns changes in ascending change order
    /** The delta link is an opaque cursor, so this provider is a documented exemption from the
        shared ordered template (@ref DataProvider::AbstractOrderedWatchDataProvider): there is no
        per-change key to sort or compare against.
    */
    string getSourceOrdering() {
        return WSO_ASCENDING;
    }

    #! Returns the path of the delta feed this provider follows, with no query string
    private abstract string getDeltaPath();

    #! Returns True if the given change should be raised as this provider's event
    private abstract bool acceptChange(hash<auto> change);

    #! Returns the name of the event this provider raises
    private abstract string getEventName();

    #! Called at the start of each poll, before the changes are read
    /** An exception ends the poll and leaves the delta link where it is; the default implementation does nothing.

        @since %SharePointDataProvider 1.5
    */
    private startPoll() {
    }

    #! Called with the changes of a poll before @ref acceptChange() is called for each of them
    /** The default implementation does nothing.

        @param changes the changes of the poll in the order of the feed, with only the last entry of each item

        @since %SharePointDataProvider 1.5
    */
    private startChanges(list<hash<auto>> changes) {
    }

    #! Returns the changes without the entries of an item that has a later one
    /** Microsoft Graph can report an item more than once in the answers of a poll; only its last entry is valid.

        @param changes all changes of the poll, in the order of the feed

        @since %SharePointDataProvider 1.5
    */
    private static list<hash<auto>> getLastEntries(list<hash<auto>> changes) {
        hash<string, int> last = {};
        foreach hash<auto> change in (changes) {
            if (exists change.id) {
                last{change.id} = $#;
            }
        }
        list<hash<auto>> rv = ();
        foreach hash<auto> change in (changes) {
            if (!exists change.id || last{change.id} == $#) {
                push rv, change;
            }
        }
        return rv;
    }

    #! Returns the configuration that defines which change feed this provider follows
    /** The feed is defined by the library or list the provider was configured with, so the cursor
        is keyed on that and survives an unrelated option edit such as a change of poll interval.
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "feed": getDeltaPath(),
        };
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_POSITION;
    }

    #! Returns the Graph resource path whose resolved ID identifies the watched SharePoint drive or list
    private abstract string getWatchAccountResourcePath();

    #! Identifies the SharePoint target by resolved site ID and drive/list ID
    private *string getWatchAccountIdentityImpl() {
        hash<auto> body = doRestCommand("GET", getWatchAccountResourcePath()).body;
        if (body.id.typeCode() != NT_STRING || !body.id.val()) {
            throw "SHAREPOINT-ERROR", "SharePoint account identity query did not return a resource id";
        }
        *string site_id = body.parentReference.siteId ?? default_site_id;
        return sprintf("sharepoint:%s:%s", site_id ?? "", body.id);
    }

    #! Resets the in-memory delta link so the next poll seeds a fresh baseline
    private resetWatchPositionImpl() {
        remove delta_link;
        first_poll = True;
    }

    #! Returns True if Microsoft Graph refused the stored delta link (HTTP 410 / resyncRequired)
    private static bool isPositionRefusedError(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        *int status = arg.status_code ?? arg."response-code";
        if (status == 410) {
            return True;
        }
        if (!status || status == 401 || status == 403 || status == 429 || status >= 500) {
            return False;
        }
        auto body = arg.body ?? arg."response-body";
        *string code = body.typeCode() == NT_HASH && body.error.typeCode() == NT_HASH
                && body.error.code.typeCode() == NT_STRING
            ? body.error.code
            : NOTHING;
        return code.val() && (code =~ /^resync/i || code == "syncStateNotFound" || code == "invalidDeltaToken");
    }

    #! Restores the delta link
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.delta_link.typeCode() != NT_STRING || !checkpoint.delta_link.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid SharePoint watch checkpoint; expecting version 1 and "
                "a non-empty delta_link";
        }
        delta_link = checkpoint.delta_link;
        # a restored delta link means the baseline has already been established
        first_poll = False;
    }

    #! Durably advances the delta link
    private commitCheckpoint(string next_delta_link) {
        if (!next_delta_link.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist an empty SharePoint delta link";
        }
        persistCheckpoint({
            "version": 1,
            "delta_link": next_delta_link,
        });
        delta_link = next_delta_link;
    }

    #! Polls once, advancing the delta link only after every change has been delivered
    /** @note The replacement delta link is stored only after every change it supersedes has been
        raised.  Storing it first would skip the whole batch if delivery then failed; storing it
        afterwards means a failure re-reads the batch, so delivery is at-least-once.
    */
    private pollOnce() {
        try {
            startPoll();

            string path = delta_link.val()
                ? SharePointDataProviderBase::stripGraphBaseUrl(delta_link)
                : getDeltaPath() + "/delta";

            list<hash<auto>> changes = ();
            *string next_delta_link;
            int page_count = 0;
            hash<string, bool> seen_paths = {path: True};
            while (True) {
                if (isStopping()) {
                    # the delta link stays where it is, so this batch is read again
                    return;
                }
                hash<auto> response = doRestCommand("GET", path);
                ++page_count;
                if (response.body.value) {
                    changes += response.body.value;
                }
                if (*string next_link = response.body."@odata.nextLink") {
                    if (page_count >= max_pagination_pages) {
                        throw "SHAREPOINT-PAGINATION-ERROR", sprintf("delta pagination exceeded maximum of %d pages "
                            "for %y", max_pagination_pages, path);
                    }
                    path = SharePointDataProviderBase::stripGraphBaseUrl(next_link);
                    if (seen_paths{path}) {
                        throw "SHAREPOINT-ERROR", sprintf("pagination loop detected: repeated @odata.nextLink %y",
                            mask_diagnostic_url(next_link));
                    }
                    seen_paths{path} = True;
                } else {
                    next_delta_link = response.body."@odata.deltaLink";
                    break;
                }
            }

            if (first_poll) {
                # on the first poll the cursor is seeded without firing events, so that turning a
                # trigger on does not replay the entire history of the library or list
                if (next_delta_link.val()) {
                    commitCheckpoint(next_delta_link);
                }
                first_poll = False;
                noteWatchPositionSucceeded();
                return;
            }

            changes = getLastEntries(changes);

            # all changes are judged before the first event is raised: a provider can need further requests for that,
            # and a failed one must not cause the events before it to be raised again with the next poll
            startChanges(changes);
            list<hash<auto>> accepted = ();
            foreach hash<auto> change in (changes) {
                if (isStopping()) {
                    # the delta link stays where it is, so this batch is read again
                    return;
                }
                if (acceptChange(change)) {
                    push accepted, change;
                }
            }

            foreach hash<auto> change in (accepted) {
                if (isStopping()) {
                    # the delta link stays where it is, so the remaining changes are read again
                    return;
                }
                notifyObservers(getEventName(), change);
            }

            # the batch has been delivered, so the replacement delta link can be made durable
            if (next_delta_link.val()) {
                commitCheckpoint(next_delta_link);
            }
            noteWatchPositionSucceeded();
        } catch (hash<ExceptionInfo> ex) {
            if (delta_link.val() && SharePointWatchDataProviderBase::isPositionRefusedError(ex)
                    && handleRefusedWatchPosition("SharePoint delta token expired or resync required")) {
                try {
                    string seed_path = getDeltaPath() + "/delta";
                    *string fresh_delta;
                    int page_count = 0;
                    hash<string, bool> seen_seed = {seed_path: True};
                    while (True) {
                        if (isStopping()) {
                            return;
                        }
                        hash<auto> resp = doRestCommand("GET", seed_path);
                        ++page_count;
                        if (*string nl = resp.body."@odata.nextLink") {
                            if (page_count >= max_pagination_pages) {
                                throw "SHAREPOINT-PAGINATION-ERROR", sprintf("delta pagination exceeded maximum "
                                    "of %d pages for %y", max_pagination_pages, seed_path);
                            }
                            seed_path = SharePointDataProviderBase::stripGraphBaseUrl(nl);
                            if (seen_seed{seed_path}) {
                                throw "SHAREPOINT-ERROR", sprintf("pagination loop detected: repeated "
                                    "@odata.nextLink %y", mask_diagnostic_url(nl));
                            }
                            seen_seed{seed_path} = True;
                        } else {
                            fresh_delta = resp.body."@odata.deltaLink";
                            break;
                        }
                    }
                    if (fresh_delta.val()) {
                        commitCheckpoint(fresh_delta);
                    }
                    first_poll = False;
                    return;
                } catch (hash<ExceptionInfo> seed_ex) {
                    LoggerWrapper::error("Error re-seeding %s watch after delta reset: %s", getEventName(),
                        log_get_masked_exception_summary(seed_ex));
                    return;
                }
            }
            # NOTE: "LoggerWrapper::error()", not a bare "error()"; AbstractDataProvider declares
            # "error(string err, string fmt, ...)", which throws rather than logging and wins overload
            # resolution, so a bare call would raise an exception from the handler reporting the error
            LoggerWrapper::error("Error polling for %s events: %s", getEventName(),
                log_get_masked_exception_summary(ex));
        }
    }
}

#! Constructor options for the document library watch providers, without the filter for file names
public const DriveWatchConstructorOptions = SharePointDataProviderBase::ConstructorOptions + {
    "site_id": cast<hash<DataProviderOptionInfo>>(SharePointDataProviderBase::ConstructorOptions."site_id" + {
        "display_name": "Site",
        "short_desc": "The SharePoint site",
        "desc": "The SharePoint site holding the document library",
        "required": True,
        "ref_data": "sites",
        "has_dependents": True,
        "on_change": ("refetch",),
    }),
    "drive_id": cast<hash<DataProviderOptionInfo>>(SharePointDataProviderBase::ConstructorOptions."drive_id" + {
        "display_name": "Document library",
        "short_desc": "The document library (drive)",
        "desc": "The document library to watch",
        "required": True,
        "ref_data": "drives",
        "depends_on": ("site_id",),
        "has_dependents": True,
        "on_change": ("refetch",),
    }),
    "folder_id": <DataProviderOptionInfo>{
        "display_name": "Folder",
        "short_desc": "The folder to watch",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "The folder to watch; leave it unset to watch the whole library",
        "ref_data": "folders",
        "depends_on": DriveItemCascade,
    },
    "recursive": <DataProviderOptionInfo>{
        "display_name": "Include subfolders",
        "short_desc": "Watch subfolders as well",
        "type": AbstractDataProviderTypeMap."*bool",
        "desc": "Watch the subfolders of the folder as well as the folder itself. Ignored if no folder is given, as "
            "the whole library is watched then",
        "default_value": False,
    },
    "poll_interval": <DataProviderOptionInfo>{
        "display_name": "Poll interval",
        "short_desc": "Polling interval in seconds",
        "type": AbstractDataProviderType::get(SoftIntOrNothingType),
        "desc": "Polling interval in seconds (minimum `" + MinPollInterval + "`, default `"
            + DefaultPollInterval + "`)",
        "default_value": DefaultPollInterval,
    },
};

#! Constructor options for the document library watch providers that raise events for files
/** @since %SharePointDataProvider 1.5
*/
public const FileWatchConstructorOptions = DriveWatchConstructorOptions + {
    "mask": <DataProviderOptionInfo>{
        "display_name": "File name mask",
        "short_desc": "The mask that file names must match",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "The mask for the names of the files. It is a regular expression if `regex` is `true`, otherwise a "
            "glob mask that must match the whole name. Backslash is literal in a glob, and `*` matches dotfiles",
        "default_value": "*",
    },
    "regex": <DataProviderOptionInfo>{
        "display_name": "Regular expression match",
        "short_desc": "If true then `mask` is treated as a regular expression",
        "type": AbstractDataProviderTypeMap."*bool",
        "desc": "If `true` then `mask` is treated as a regular expression instead of a glob pattern",
        "default_value": False,
    },
};

#! Common base for the watch providers of a document library
/** The delta feed always covers the whole library, as Microsoft Graph documents it only for the root of a library.  The
    options \c folder_id, \c recursive, \c mask and \c regex are therefore applied to each change of the feed: a change
    that they leave out raises no event, and the position in the feed advances past it.

    Folders are compared by their IDs, as the items of a delta feed give the ID of their parent folder but not its path.
    With \c recursive, the parents of a folder are taken from the changes of the same poll or else requested, and are
    forgotten after the poll, as folders can be moved.

    The options are not part of the identity of the feed, so a changed filter continues from the stored position and
    raises no events for older changes.

    @note
    - a file that is moved into the watched folder is a change of the file and can raise an event; one that is moved
      out of it raises none
    - events are raised only for items that are in the feed: if a folder is moved into the watched folder, a file in
      it raises no event unless the feed has an entry for the file itself
    - a renamed file is judged by its new name

    @since %SharePointDataProvider 1.5
*/
public class SharePointDriveWatchDataProviderBase inherits SharePointWatchDataProviderBase {
    private {
        #! The ID of the watched folder as given; not set if the whole library is watched
        *string watch_folder_id;

        #! Watch the subfolders of the folder as well
        bool watch_recursive = False;

        #! The regular expression that file names must match; not set if all names match
        *string name_regex;

        #! The ID of the watched folder as the server gives it
        *string folder_id;

        #! The parents of the folders that are known in the current poll; the value is empty if there is none
        hash<string, string> folder_parents = {};
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointWatchDataProviderBase(rest, options) {
        setWatchOptions(options);
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options, hash<string, hash<DataProviderOptionInfo>> con_opts)
            : SharePointWatchDataProviderBase(options, con_opts) {
        setWatchOptions(options);
    }

    #! Starts the event provider
    /** @throw SHAREPOINT-FOLDER-ERROR the folder to watch does not exist or is not a folder
    */
    observersReady() {
        if (exists watch_folder_id && !isActive()) {
            try {
                resolveWatchedFolder();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "SHAREPOINT-FOLDER-ERROR") {
                    rethrow;
                }
                # any other error can be temporary: each poll looks the folder up again
                LoggerWrapper::error("Error looking up the folder watched for %s events: %s", getEventName(),
                    log_get_masked_exception_summary(ex));
            }
        }
        SharePointWatchDataProviderBase::observersReady();
    }

    #! Applies the options of the filter
    /** @throw ONEDRIVE-ITEM-ERROR the folder given is not a drive item ID
        @throw CONSTRUCTOR-ERROR the mask is not a valid regular expression
    */
    private setWatchOptions(*hash<auto> options) {
        if (options.folder_id.val()) {
            watch_folder_id = getItemIdPathSegment(options.folder_id, "folder ID");
            watch_recursive = options.recursive ?? False;
        }
        # an empty mask is the same as none
        if (options.mask.val() && (options.regex || options.mask != "*")) {
            name_regex = options.regex ? options.mask : Util::filename_glob_to_regex(options.mask);
            try {
                bool compiled = regex("", name_regex);
                remove compiled;
            } catch (hash<ExceptionInfo> ex) {
                throw "CONSTRUCTOR-ERROR", sprintf("the file name mask %y is not a valid regular expression: %s: %s",
                    options.mask, ex.err, ex.desc);
            }
        }
    }

    #! Returns the Graph resource path for the watched drive
    private string getWatchAccountResourcePath() {
        return getDriveBasePath(NOTHING);
    }

    #! Resets the in-memory delta link and cached folder parent map
    private resetWatchPositionImpl() {
        SharePointWatchDataProviderBase::resetWatchPositionImpl();
        folder_parents = {};
    }

    #! Looks up the watched folder and stores its ID
    /** @throw SHAREPOINT-FOLDER-ERROR the folder does not exist or is not a folder
    */
    private resolveWatchedFolder() {
        hash<auto> item;
        try {
            item = getFolderItem(watch_folder_id);
        } catch (hash<ExceptionInfo> ex) {
            if (SharePointRecordTableDataProvider::isNotFound(ex)) {
                throw "SHAREPOINT-FOLDER-ERROR", sprintf("the folder to watch with ID %y does not exist in the "
                    "document library with ID %y", watch_folder_id, default_drive_id);
            }
            rethrow;
        }
        if (!exists item.folder) {
            throw "SHAREPOINT-FOLDER-ERROR", sprintf("the item with ID %y in the document library with ID %y is not a "
                "folder and cannot be watched", watch_folder_id, default_drive_id);
        }
        folder_id = item.id;
    }

    #! Requests the ID, the parent and the kind of an item
    private hash<auto> getFolderItem(string id) {
        return doRestCommand("GET", getDriveBasePath(NOTHING) + "/items/" + getItemIdPathSegment(id, "folder ID")
            + "?$select=id,folder,parentReference").body;
    }

    #! Looks up the watched folder again, as it can have been removed
    private startPoll() {
        folder_parents = {};
        if (exists watch_folder_id) {
            resolveWatchedFolder();
        }
    }

    #! Stores the parents of the folders among the changes
    private startChanges(list<hash<auto>> changes) {
        if (!watch_recursive) {
            return;
        }
        map folder_parents{$1.id} = $1.parentReference.id ?? "", changes,
            exists $1.folder && !exists $1.deleted && $1.id.val();
    }

    #! Returns the ID of the parent of a folder, or an empty string if it has none
    private string getParentFolderId(string id) {
        if (!folder_parents.hasKey(id)) {
            string parent = "";
            try {
                parent = getFolderItem(id).parentReference.id ?? "";
            } catch (hash<ExceptionInfo> ex) {
                # a folder that was removed since the feed was read is not in the watched folder any more
                if (!SharePointRecordTableDataProvider::isNotFound(ex)) {
                    rethrow;
                }
            }
            folder_parents{id} = parent;
        }
        return folder_parents{id};
    }

    #! Returns @ref True if the changed item is in the watched folder
    private bool isInWatchedFolder(hash<auto> change) {
        if (!exists watch_folder_id) {
            return True;
        }
        string parent = change.parentReference.id ?? "";
        # folders cannot be nested in a circle, but parents that are read one after the other can look like that if
        # folders are moved meanwhile
        hash<string, bool> seen = {};
        while (parent.val() && !seen{parent}) {
            if (parent == folder_id) {
                return True;
            }
            if (!watch_recursive) {
                return False;
            }
            seen{parent} = True;
            parent = getParentFolderId(parent);
        }
        return False;
    }

    #! Returns @ref True if the name of the changed file matches the mask
    private bool matchesName(hash<auto> change) {
        return !exists name_regex || (change.name.val() && regex(change.name, name_regex));
    }
}

#! Watch provider for documents added to a document library
public class SharePointNewFileDataProvider inherits SharePointDriveWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_FILE,
            "type": "SharePointNewFileDataProvider",
            "supports_observable": True,
            "constructor_options": FileWatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointDriveWatchDataProviderBase(rest, options) {
    }

    constructor(*hash<auto> options) : SharePointDriveWatchDataProviderBase(options, FileWatchConstructorOptions) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private string getEventName() { return EVENT_NEW_FILE; }
    private string getDeltaPath() { return getDriveBasePath(NOTHING) + "/root"; }

    #! Accepts files that have just appeared
    /** A delta entry carries the item as it now stands, not what changed about it, so "new" is read
        as an item whose creation and last modification are the same moment.  A deleted item carries
        a \c deleted facet and is not a new file whatever its timestamps say.
    */
    private bool acceptChange(hash<auto> change) {
        return !exists change.deleted && exists change.file
            && change.createdDateTime == change.lastModifiedDateTime
            && matchesName(change) && isInWatchedFolder(change);
    }

    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_NEW_FILE: <DataProviderMessageInfo>{
                "desc": "Fired when a file is added to the document library",
                "type": OneDriveDataProvider::OneDriveDriveItemDataType,
            },
        };
    }

    private auto getExampleEventDataImpl(string event_id) {
        return SharePointEventExamples::getDriveItemExample(True);
    }
}

#! Watch provider for documents modified in a document library
public class SharePointFileModifiedDataProvider inherits SharePointDriveWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_FILE_MODIFIED,
            "type": "SharePointFileModifiedDataProvider",
            "supports_observable": True,
            "constructor_options": FileWatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointDriveWatchDataProviderBase(rest, options) {
    }

    constructor(*hash<auto> options) : SharePointDriveWatchDataProviderBase(options, FileWatchConstructorOptions) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private string getEventName() { return EVENT_FILE_MODIFIED; }
    private string getDeltaPath() { return getDriveBasePath(NOTHING) + "/root"; }

    #! Accepts files that existed before this change
    private bool acceptChange(hash<auto> change) {
        return !exists change.deleted && exists change.file
            && change.createdDateTime != change.lastModifiedDateTime
            && matchesName(change) && isInWatchedFolder(change);
    }

    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_FILE_MODIFIED: <DataProviderMessageInfo>{
                "desc": "Fired when a file in the document library is modified",
                "type": OneDriveDataProvider::OneDriveDriveItemDataType,
            },
        };
    }

    private auto getExampleEventDataImpl(string event_id) {
        return SharePointEventExamples::getDriveItemExample(False);
    }
}

#! Watch provider for folders added to a document library
public class SharePointNewFolderDataProvider inherits SharePointDriveWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_FOLDER,
            "type": "SharePointNewFolderDataProvider",
            "supports_observable": True,
            "constructor_options": DriveWatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointDriveWatchDataProviderBase(rest, options) {
    }

    constructor(*hash<auto> options) : SharePointDriveWatchDataProviderBase(options, DriveWatchConstructorOptions) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private string getEventName() { return EVENT_NEW_FOLDER; }
    private string getDeltaPath() { return getDriveBasePath(NOTHING) + "/root"; }

    #! Accepts folders that have just appeared
    /** The library's own root folder appears in the delta feed whenever something below it changes and is not a
        newly created folder, so it is excluded by its \c root facet.  Its parent reference cannot be used for that:
        Microsoft Graph gives no \c parentReference.path for any item of a delta feed.
    */
    private bool acceptChange(hash<auto> change) {
        return !exists change.deleted && exists change.folder && !exists change.root
            && change.createdDateTime == change.lastModifiedDateTime
            && isInWatchedFolder(change);
    }

    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_NEW_FOLDER: <DataProviderMessageInfo>{
                "desc": "Fired when a folder is added to the document library",
                "type": OneDriveDataProvider::OneDriveDriveItemDataType,
            },
        };
    }

    private auto getExampleEventDataImpl(string event_id) {
        return SharePointEventExamples::getFolderExample();
    }
}

#! Constructor options for the list watch provider
public const ListWatchConstructorOptions = SharePointDataProviderBase::ConstructorOptions + {
    "site_id": cast<hash<DataProviderOptionInfo>>(SharePointDataProviderBase::ConstructorOptions."site_id" + {
        "display_name": "Site",
        "short_desc": "The SharePoint site",
        "desc": "The SharePoint site holding the list",
        "required": True,
        "ref_data": "sites",
        "has_dependents": True,
        "on_change": ("refetch",),
    }),
    "list_id": <DataProviderOptionInfo>{
        "display_name": "List",
        "short_desc": "The list to watch",
        "type": AbstractDataProviderTypeMap."string",
        "desc": "The list to watch for new items",
        "required": True,
        "ref_data": "lists",
        "depends_on": ("site_id",),
    },
    "poll_interval": <DataProviderOptionInfo>{
        "display_name": "Poll interval",
        "short_desc": "Polling interval in seconds",
        "type": AbstractDataProviderType::get(SoftIntOrNothingType),
        "desc": "Polling interval in seconds (minimum `" + MinPollInterval + "`, default `"
            + DefaultPollInterval + "`)",
        "default_value": DefaultPollInterval,
    },
};

#! Watch provider for items added to a list
/** The event keeps the \c new-row name the TypeScript trigger used, so flows built on it keep
    resolving.
*/
public class SharePointNewRowDataProvider inherits SharePointWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_ROW,
            "type": "SharePointNewRowDataProvider",
            "supports_observable": True,
            "constructor_options": ListWatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! The list this provider watches
        *string watch_list_id;
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointWatchDataProviderBase(rest, options) {
        watch_list_id = options.list_id;
    }

    constructor(*hash<auto> options) : SharePointWatchDataProviderBase(options, ListWatchConstructorOptions) {
        watch_list_id = options.list_id;
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private string getEventName() { return EVENT_NEW_ROW; }

    private string getWatchAccountResourcePath() {
        return getListBasePath({"list_id": watch_list_id});
    }

    private string getDeltaPath() {
        return getListBasePath({"list_id": watch_list_id}) + "/items";
    }

    #! Accepts items that have just appeared
    private bool acceptChange(hash<auto> change) {
        return !exists change.deleted
            && change.createdDateTime == change.lastModifiedDateTime;
    }

    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_NEW_ROW: <DataProviderMessageInfo>{
                "desc": "Fired when an item is added to the list",
                "type": SharePointListItemDataType,
            },
        };
    }

    private auto getExampleEventDataImpl(string event_id) {
        try {
            string path = getListBasePath({"list_id": watch_list_id})
                + "/items?$expand=fields&$top=1&$orderby=createdDateTime desc";
            list<hash<auto>> items = getAllPages(path, 1, NonIndexedQueryHeaders);
            if (items) {
                return items[0];
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getExampleEventDataImpl: %s", log_get_masked_exception_summary(ex));
        }
        return SharePointEventExamples::getListItemExample();
    }
}

#! Events container data provider
public class SharePointEventsDataProvider inherits SharePointDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "events",
            "type": "SharePointEventsDataProvider",
            "supports_children": True,
            "constructor_options": SharePointDataProviderBase::ConstructorOptions,
            "children_can_support_observers": True,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! The data provider classes of the events
        /** @since %SharePointDataProvider 1.7
        */
        const ChildMap = {
            EVENT_NEW_FILE: Class::forName("SharePointDataProvider::SharePointNewFileDataProvider"),
            EVENT_FILE_MODIFIED:
                Class::forName("SharePointDataProvider::SharePointFileModifiedDataProvider"),
            EVENT_NEW_FOLDER: Class::forName("SharePointDataProvider::SharePointNewFolderDataProvider"),
            EVENT_NEW_ROW: Class::forName("SharePointDataProvider::SharePointNewRowDataProvider"),
        };

        #! The names of the options of the connection, which are not options of an event
        /** @since %SharePointDataProvider 1.7
        */
        const ConnectionOptions = keys OneDriveDataProvider::OneDriveDataProviderBase::ConstructorOptions;
    }

    #! Returns the names of the options of an event's provider that are not options of the event
    /** Its action does not offer them, and a value for them in the data context does not reach the event: the options
        of the connection, and for a new list item also the document library, which a list does not have

        @param name the name of the event

        @return the names of the options that are left out

        @since %SharePointDataProvider 1.7
    */
    static list<string> getExcludedOptions(string name) {
        return name == EVENT_NEW_ROW ? ConnectionOptions + "drive_id" : ConnectionOptions;
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : SharePointDataProviderBase(rest, options) {
    }

    constructor(*hash<auto> options) : SharePointDataProviderBase(options) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (!cls) {
            return;
        }
        return DataProviderActionCatalog::createEventProvider(cls, rest, getExcludedOptions(name), {
            "site_id": default_site_id,
            "drive_id": default_drive_id,
        });
    }
}

#! Example event payloads, used when a live sample cannot be read
public class SharePointEventExamples {
    #! Returns an example drive item
    /** @param created if the example should look newly created

        @return an example drive item
    */
    static hash<auto> getDriveItemExample(bool created) {
        string ts = created ? "2026-04-09T12:00:00Z" : "2026-04-09T12:00:00Z";
        return {
            "id": "01SOISHHU5OH3QHANXWZGJWXLHS5THDK4K",
            "name": "quarterly-report.pdf",
            "size": 148213,
            "webUrl": "https://contoso.sharepoint.com/Shared%20Documents/quarterly-report.pdf",
            "createdDateTime": ts,
            "lastModifiedDateTime": created ? ts : "2026-04-10T09:15:00Z",
            "file": {
                "mimeType": "application/pdf",
            },
            "parentReference": {
                "driveId": "b!abcdef0123456789",
                "id": "01SOISHHV6Y2GOVW7725BZO354PWSELRRZ",
            },
        };
    }

    #! Returns an example folder
    /** @return an example folder
    */
    static hash<auto> getFolderExample() {
        return {
            "id": "01SOISHHU5OH3QHANXWZGJWXLHS5THDK5L",
            "name": "Contracts",
            "webUrl": "https://contoso.sharepoint.com/Shared%20Documents/Contracts",
            "createdDateTime": "2026-04-09T12:00:00Z",
            "lastModifiedDateTime": "2026-04-09T12:00:00Z",
            "folder": {
                "childCount": 0,
            },
            "parentReference": {
                "driveId": "b!abcdef0123456789",
                "id": "01SOISHHV6Y2GOVW7725BZO354PWSELRRZ",
            },
        };
    }

    #! Returns an example list item
    /** @return an example list item
    */
    static hash<auto> getListItemExample() {
        return {
            "id": "1",
            "webUrl": "https://contoso.sharepoint.com/Lists/Orders/1_.000",
            "eTag": "\"a1b2c3d4-0000-0000-0000-000000000000,1\"",
            "createdDateTime": "2026-04-09T12:00:00Z",
            "lastModifiedDateTime": "2026-04-09T12:00:00Z",
            "fields": {
                "Title": "Order 1001",
            },
        };
    }
}
}
