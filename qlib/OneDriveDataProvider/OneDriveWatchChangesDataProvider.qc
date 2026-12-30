# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OneDriveDataProvider module definition

/** OneDriveWatchChangesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OneDriveDataProvider module
public namespace OneDriveDataProvider {
#! Watch provider for file changes using delta query
public class OneDriveWatchChangesDataProvider inherits OneDriveDataProviderBase,
        DataProvider::AbstractWatchDataProviderBase {
    public {
        #! Watch constructor options
        const WatchConstructorOptions = ConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "Polling interval in seconds",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum `" + MinPollInterval + "`, default `"
                    + DefaultPollInterval + "`)",
                "default_value": DefaultPollInterval,
            },
        };

        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_FILE_CHANGE,
            "type": "OneDriveWatchChangesDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! Delta link for tracking changes
        *string delta_link;

        #! Flag to track first poll (seed cursor without firing events)
        bool first_poll = True;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : OneDriveDataProviderBase(rest),
              AbstractWatchDataProviderBase(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options)
            : OneDriveDataProviderBase(options),
              AbstractWatchDataProviderBase(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Polls for changes using delta query
    #! The Microsoft Graph delta feed returns changes in ascending change order
    /** The delta link is an opaque cursor, so this provider is a documented exemption from the
        shared ordered template (@ref DataProvider::AbstractOrderedWatchDataProvider): there is no
        per-change key to sort or compare against. Changes are delivered in the order the delta feed
        returns them, and the replacement delta link is made durable only once every change has been
        delivered.
    */
    string getSourceOrdering() {
        return WSO_ASCENDING;
    }

    #! Refuses in-place connection updates because this provider tracks a per-account delta link
    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_POSITION;
    }

    #! Identifies the OneDrive account by the drive's immutable ID
    private *string getWatchAccountIdentityImpl() {
        hash<auto> body = doRestCommand("GET", getDriveBasePath()).body;
        if (body.id.typeCode() != NT_STRING || !body.id.val()) {
            throw "ONEDRIVE-ERROR", "OneDrive drive endpoint did not return a drive id";
        }
        return "onedrive:" + body.id;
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

    #! Returns the configuration that defines which change feed this provider follows
    /** The delta feed is scoped to the authenticated user's drive root, which is fixed rather than
        configurable, so no option defines the stream and the delta link stays valid across any
        option edit.  The scope is still declared explicitly: an identity of @ref NOTHING would
        leave the embedder keying the cursor on the whole configuration, so tuning the poll interval
        would discard the delta link and re-seed the feed.

        @since OneDriveDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "drive": getDriveBasePath() + "/root",
        };
    }

    #! Restores the delta link
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.delta_link.typeCode() != NT_STRING || !checkpoint.delta_link.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid OneDrive watch checkpoint; expecting version 1 and a "
                "non-empty delta_link";
        }
        delta_link = checkpoint.delta_link;
        # a restored delta link means the baseline has already been established
        first_poll = False;
    }

    #! Durably advances the delta link
    private commitCheckpoint(string next_delta_link) {
        if (!next_delta_link.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist an empty OneDrive delta link";
        }
        persistCheckpoint({
            "version": 1,
            "delta_link": next_delta_link,
        });
        delta_link = next_delta_link;
    }

    #! Polls once, advancing the delta link only after every change has been delivered
    /** @note The replacement delta link is stored only after every change it supersedes has been
        raised. Storing it first would skip the whole batch if delivery then failed; storing it
        afterwards means a failure re-reads the batch, so delivery is at-least-once.
    */
    private pollOnce() {
        try {
            string path;
            if (delta_link) {
                # Use the delta link from the previous poll
                # Strip the base URL prefix if present
                path = delta_link;
                path =~ s/^https:\/\/graph\.microsoft\.com\/v1\.0\///;
            } else {
                # Initial delta request — get latest token
                path = getDriveBasePath() + "/root/delta?token=latest";
            }

            # Fetch all pages of changes
            list<hash<auto>> changes = ();
            *string next_delta_link;
            while (True) {
                if (isStopping()) {
                    # the delta link stays where it is, so this batch is read again
                    return;
                }
                hash<auto> response = doRestCommand("GET", path);
                if (response.body.value) {
                    changes += response.body.value;
                }
                if (*string next_link = response.body."@odata.nextLink") {
                    next_link =~ s/^https:\/\/graph\.microsoft\.com\/v1\.0\///;
                    path = next_link;
                } else {
                    next_delta_link = response.body."@odata.deltaLink";
                    break;
                }
            }

            if (first_poll) {
                # On first poll, seed the cursor without firing events
                if (next_delta_link.val()) {
                    commitCheckpoint(next_delta_link);
                }
                first_poll = False;
                noteWatchPositionSucceeded();
                return;
            }

            # Notify observers for each change
            foreach hash<auto> item in (changes) {
                if (isStopping()) {
                    # the delta link stays where it is, so the remaining changes are read again
                    return;
                }
                notifyObservers(EVENT_FILE_CHANGE, item);
            }

            # the batch has been delivered, so the replacement delta link can be made durable
            if (next_delta_link.val()) {
                commitCheckpoint(next_delta_link);
            }
            noteWatchPositionSucceeded();
        } catch (hash<ExceptionInfo> ex) {
            if (delta_link.val() && OneDriveWatchChangesDataProvider::isPositionRefusedError(ex)
                    && handleRefusedWatchPosition("OneDrive delta token expired or resync required")) {
                try {
                    hash<auto> resp = doRestCommand("GET", getDriveBasePath() + "/root/delta?token=latest");
                    if (resp.body."@odata.deltaLink".val()) {
                        commitCheckpoint(resp.body."@odata.deltaLink");
                    }
                    first_poll = False;
                    return;
                } catch (hash<ExceptionInfo> seed_ex) {
                    LoggerWrapper::error("Error re-seeding %s watch after delta reset: %s", EVENT_FILE_CHANGE,
                        log_get_masked_exception_summary(seed_ex));
                    return;
                }
            }
            # NOTE: "LoggerWrapper::error()", not a bare "error()"; AbstractDataProvider declares
            # "error(string err, string fmt, ...)", which throws rather than logging and wins overload
            # resolution, so a bare call would raise an exception from the handler that reports the error
            LoggerWrapper::error("Error polling for %s events: %s", EVENT_FILE_CHANGE,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Returns example event data
    private auto getExampleEventDataImpl(string event_id) {
        try {
            # the example data is requested once, without retries
            hash<auto> response = DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
                return doRestCommand("GET", getDriveBasePath() + "/root/children?$top=1");
            });
            if (response.body.value) {
                return response.body.value[0];
            }
        } catch () {
        }
        return {
            "id": "0123456789abc",
            "name": "example-file.txt",
            "size": 1024,
            "webUrl": "https://onedrive.live.com/...",
            "createdDateTime": "2026-04-09T12:00:00Z",
            "lastModifiedDateTime": "2026-04-09T12:00:00Z",
            "file": {
                "mimeType": "text/plain",
            },
        };
    }

    #! Returns the event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            EVENT_FILE_CHANGE: <DataProviderMessageInfo>{
                "desc": "Fired when a file or folder is created, modified, or deleted in OneDrive",
                "type": OneDriveDriveItemDataType,
            },
        };
    }
}

#! Events container data provider
public class OneDriveEventsDataProvider inherits OneDriveDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "events",
            "type": "OneDriveEventsDataProvider",
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "children_can_support_observers": True,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! The names of the options that belong to the connection; the actions of the events do not have them
        const ConnectionOptions = keys OneDriveDataProviderBase::ConstructorOptions;

        #! The classes of the events
        const ChildMap = {
            EVENT_FILE_CHANGE:
                Class::forName("OneDriveDataProvider::OneDriveWatchChangesDataProvider"),
        };
    }

    constructor(RestClientIo::RestClientIo rest) : OneDriveDataProviderBase(rest) {}
    constructor(*hash<auto> options) : OneDriveDataProviderBase(options) {}
    string getName() { return ProviderInfo.name; }

    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given event provider or @ref nothing if the event is unknown
    /** The child carries the event's option declarations, and has the values of the options that are set on the
        event's action if it is created to start the event (see
        @ref DataProvider::DataProviderActionCatalog::createEventProvider()).  It is also created to list the
        events, before any value is set.
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (!cls) {
            return;
        }
        return DataProviderActionCatalog::createEventProvider(cls, rest, ConnectionOptions);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}
}
