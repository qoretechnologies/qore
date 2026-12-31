# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SquarespaceWatchDataProviderBase.qc Base class for Squarespace polling watch data providers

/*  SquarespaceWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SquarespaceDataProvider module
public namespace SquarespaceDataProvider {

#! Base class for Squarespace polling watch data providers
public class SquarespaceWatchDataProviderBase inherits SquarespaceDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum " + MinPollInterval + ")",
                "default_value": DefaultPollInterval,
            },
            "start_date": <DataProviderOptionInfo>{
                "display_name": "Start date",
                "short_desc": "Only report events from this date/time on",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only report events from this date/time on. If not provided, starts from now.",
            },
        };
    }

    #! Creates the object with a REST client
    constructor(SquarespaceRestClient::SquarespaceRestClientIo rest, *hash<auto> options)
            : SquarespaceDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(options, DefaultPollInterval, MinPollInterval) {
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

    #! Returns the query parameters for the records that were modified at or after the given date, until now
    /** The range starts one millisecond earlier, as the service has the records after its start and does not say if a
        record at the start itself is one of them; the watch leaves out what is before its position.  A record that is
        modified after this request is in the next one, which starts at the last record that was reported.
    */
    private hash<auto> getWatchParams(date since) {
        return getModifiedParams(since - 1ms, NOTHING, True);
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
    /** Squarespace uses camelCase: modifiedOn / createdOn
    */
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.modifiedOn ?? record.createdOn;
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
            "createdOn": "2026-01-30T10:30:00.000Z",
            "modifiedOn": "2026-01-30T10:30:00.000Z",
        };
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
    }

    #! Fetches records created/updated since the given date
    /** Subclasses must implement this to poll their specific Squarespace API endpoint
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

} # namespace SquarespaceDataProvider
