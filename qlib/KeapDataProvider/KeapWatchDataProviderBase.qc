# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapWatchDataProviderBase.qc Base class for Keap polling watch data providers

/*  KeapWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! Base class for Keap polling watch data providers
public class KeapWatchDataProviderBase inherits KeapDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntType),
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
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval),
                  options.start_date) {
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

    #! Returns the record's identity using the provider's own accessor
    private *string getWatchRecordId(hash<auto> record) {
        return getRecordId(record);
    }

    #! Returns the record's position in the feed using the provider's own accessor
    private *date getWatchRecordTimestamp(hash<auto> record) {
        return getRecordTimestamp(record);
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        log(LoggerLevel::ERROR, "Error polling %s: %s", getEventName(), log_get_masked_exception_summary(ex));
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        log(LoggerLevel::INFO, "%s", vsprintf(fmt, argv));
    }

    #! Returns the date of the creation
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.date_created ?? record.creation_date;
        if (ts) {
            return date(ts);
        }
    }

    #! Returns the records of a list that were created since the given date, the newest first
    /** Keap could list a record only after a later one was reported; it would never be reported then.  So the records
        of the last minute are left to the next look, which covers a record that is listed up to a minute late.

        @param list_info the list
        @param path the path of the list
        @param date_field the field with the date of the creation
        @param since the start date

        @since KeapDataProvider 1.7
    */
    private list<hash<auto>> fetchCreated(hash<KeapListInfo> list_info, string path, string date_field, date since) {
        date look = now_us();
        return select fetchNewest(list_info, path, date_field, since), isOlderThanLook($1, look);
    }

    #! Returns the records of a list since the given date, the newest first
    /** The list is read page by page until a page has only older records.  A record that is created or changed
        meanwhile is the first one, so that it moves the others to a later page; the next look finds it.

        @param list_info the list
        @param path the path of the list
        @param date_field the field with the date, which the list can also be ordered by
        @param since the start date
        @param filter a filter with the start date, if Keap has one for this field

        @since KeapDataProvider 1.7
    */
    private list<hash<auto>> fetchNewest(hash<KeapListInfo> list_info, string path, string date_field, date since,
            *string filter) {
        list<hash<auto>> rv = ();
        readPages(path, list_info.name, {
            "filter": filter ? filter + "==" + formatDateTime(since) : NOTHING,
            "order_by": date_field + " desc",
            "page_size": DefaultPageSize,
            "fields": list_info.fields ? list_info.fields.join(",") : NOTHING,
        }, bool sub (list<auto> records) {
            rv += map KeapRecords::read(list_info.name, $1), records;
            return !isExampleRequest() && !isStopping()
                && (select records, $1{date_field} && date($1{date_field}) >= since).val();
        });
        return rv;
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

    #! Returns example event data for documentation/testing
    private auto getExampleEventDataImpl(string event_id) {
        # Try to get a real record from the API
        try {
            # the example data is requested once, without retries
            list<hash<auto>> records = DataProviderRetryUtil::runWithoutRetries(list<hash<auto>> sub () {
                return fetchRecords(now_us() - 30D);
            });
            if (records) {
                return records[0];
            }
        } catch () {
            # Fall through to fake data if API call fails
        }
        # Fall back to fake example data
        return getFakeExampleData();
    }

    #! Returns fake example data when no real records are available
    private hash<auto> getFakeExampleData() {
        return {
            "id": "EXAMPLE_ID_12345",
            "date_created": "2026-01-30T10:30:00Z",
            "last_updated": "2026-01-30T10:30:00Z",
        };
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
    }

    #! Fetches records created/updated since the given date
    /** Subclasses must implement this to poll their specific Keap API endpoint
    */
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

} # namespace KeapDataProvider
