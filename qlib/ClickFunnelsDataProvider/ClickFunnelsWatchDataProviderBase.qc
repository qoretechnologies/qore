# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ClickFunnelsWatchDataProviderBase.qc Base class for ClickFunnels polling watch providers

/*  ClickFunnelsWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

public namespace ClickFunnelsDataProvider {

#! Base class for ClickFunnels polling watch data providers
public class ClickFunnelsWatchDataProviderBase inherits ClickFunnelsDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions
                + ClickFunnelsDataProviderBase::WorkspaceIdSearchOption + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum " + MinPollInterval + ")",
                "default_value": DefaultPollInterval,
            },
            "start_date": <DataProviderOptionInfo>{
                "display_name": "Start date",
                "short_desc": "Only detect records created after this date",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only detect records created after this date/time",
            },
        };

        #! The number of records that a poll reads at most
        /** @since ClickFunnelsDataProvider 1.5
        */
        const MaxRecordsPerPoll = 1000;

        #! The number of records that ClickFunnels returns at most in one answer
        /** @since ClickFunnelsDataProvider 1.5
        */
        const MaxPageSize = 100;
    }

    #! Creates the object with a REST client
    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval),
                  options.start_date) {
        if (options.workspace_id) {
            setWorkspaceId(options.workspace_id);
        }
    }

    #! Destructor - stops the polling thread
    destructor() {
        stopEventsIntern();
    }

    #! The upstream ordering is not guaranteed, so the watch orders records itself before delivery
    /** Records are sorted by their timestamp and delivered oldest-first, and the durable cursor
        advances only after a record has been delivered successfully.
    */
    string getSourceOrdering() {
        return WSO_UNKNOWN;
    }

    #! Returns the newest records of a list
    /** ClickFunnels lists the oldest records first, and a poll reads only a part of a long list.  If all records read
        are new, there can be older new ones, which are not reported; the log then has a warning.

        @param path the path of the list
        @param updated True to return the records that were changed last, False for the ones that were created last

        @return up to @ref MaxRecordsPerPoll records, the newest one first, and each one once
    */
    private list<hash<auto>> fetchNewest(string path, bool updated = False) {
        list<auto> records = fetchAllPages(path, {
            "sort_property": updated ? "updated_at" : "id",
            "sort_order": "desc",
            "per_page": MaxPageSize,
        }, MaxRecordsPerPoll);
        if (records.size() >= MaxRecordsPerPoll) {
            *date oldest = getWatchRecordTimestamp(records.last());
            if (exists oldest && oldest > getLastCheck()) {
                log(LoggerLevel::WARN, "%s: all %d records that this poll read are new; if there are also new ones "
                    "before %s, they are not reported", getEventName(), records.size(),
                    oldest.format("YYYY-MM-DD HH:mm:SS Z"));
            }
        }
        # a page starts after the last record of the page before; if that record is changed in the meantime, it is the
        # first one of the list, and the same records come again. The last state of a record is the one to keep: another
        # record that was changed later can be in the same page, and the next poll starts after the time of that one
        *hash<string, hash<auto>> by_id = map {getRecordId($1): $1}, records;
        return by_id ? by_id.values() : ();
    }

    #! Returns the record's identity using the provider's own accessor
    private *string getWatchRecordId(hash<auto> record) {
        return getRecordId(record);
    }

    #! Returns the record's position in the feed using the provider's own accessor
    private *date getWatchRecordTimestamp(hash<auto> record) {
        return getRecordTimestamp(record);
    }

    #! Returns the values of the action that select the records of the feed
    /** A position in the records of one workspace, form or course says nothing about those of another one.

        @since ClickFunnelsDataProvider 1.4
    */
    private hash<auto> getWatchChoiceImpl() {
        return getWatchFilterIdentity();
    }

    #! Returns the options that decide which records the feed returns
    /** This implementation returns the workspace; a feed that is not read by its workspace overrides this method.

        @since ClickFunnelsDataProvider 1.3
    */
    private hash<auto> getWatchFilterIdentity() {
        return {"workspace_id": workspace_id};
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        log(LoggerLevel::ERROR, "Error polling %s: %s", getEventName(), log_get_masked_exception_summary(ex));
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        log(LoggerLevel::INFO, "%s", vsprintf(fmt, argv));
    }

    #! Returns the timestamp from a record for deduplication
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.created_at ?? record.updated_at;
        if (ts) {
            return date(ts);
        }
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventName(): <DataProviderMessageInfo>{
                "desc": sprintf("Fired when a new %s event is detected", getEventName()),
                "type": getRecordDataType(),
            },
        };
    }

    #! Returns example event data
    private auto getExampleEventDataImpl(string event_id) {
        try {
            list<hash<auto>> records = fetchRecords(now_us() - 30D);
            if (records) {
                return records[0];
            }
        } catch () {
        }
        return getFakeExampleData();
    }

    #! Returns fake example data
    private hash<auto> getFakeExampleData() {
        return {
            "id": 12345,
            "created_at": "2026-01-30T10:30:00Z",
            "updated_at": "2026-01-30T10:30:00Z",
        };
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
    }

    #! Fetches records created/updated since the given date
    abstract private list<hash<auto>> fetchRecords(date since);

    #! Returns the event name for notifications
    abstract private string getEventName();

    #! Returns the data type for event records
    abstract private AbstractDataProviderType getRecordDataType();

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return NOTHING;
    }

    private pollOnce(DataProvider::WatchCheckpointCommit commit) {
        runWithRestSnapshot(sub () {
            AbstractTimestampWatchDataProvider::pollOnce(commit);
        });
    }
}

} # namespace ClickFunnelsDataProvider
