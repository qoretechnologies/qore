# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file TableauPollEventDataProviderBase.qc Base class for Tableau polling event data providers

/*  TableauPollEventDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the TableauDataProvider module
public namespace TableauDataProvider {

#! Base class for Tableau polling event data providers
public class TableauPollEventDataProviderBase inherits TableauDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Constructor options for polling watch providers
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
                "short_desc": "Only detect records created at or after this date",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only detect records created at or after this date/time",
            },
        };

        #! The highest number of records that one look reads; the next look goes on with the newer ones
        /** The next look asks for the records from the second of the last one on.  Tableau gives the creation time in
            seconds: if 10,000 or more records were created in the same second, the trigger cannot go on after them.

            @since TableauDataProvider 1.8
        */
        const MaxLookRecords = 10000;
    }

    #! Creates the object with a REST client
    constructor(TableauRestClient::TableauRestClientIo rest, *hash<auto> options)
            : TableauDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(options, DefaultPollInterval, MinPollInterval) {
    }

    #! Destructor - stops the polling thread
    destructor() {
        stopEventsIntern();
    }

    #! The upstream ordering is not relied on; records are ordered by timestamp before delivery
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

    #! Returns the time when the record was created, which is its position in the feed
    /** The requests select the records by this time. The time of a change cannot be the position: it would pass by
        records that were created before it.
    */
    private *date getRecordTimestamp(hash<auto> record) {
        if (*string ts = record.createdAt) {
            return date(ts);
        }
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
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
    /** A real record is requested once, without retries; the fake example data is returned if the request fails
    */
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
            "createdAt": "2026-01-30T10:30:00Z",
            "updatedAt": "2026-01-30T10:30:00Z",
        };
    }

    #! Returns the records created at or after the given date, the oldest first
    /** @param path the API path
        @param result_key the path of the records in the response
        @param since the date

        @return at most @ref MaxLookRecords records. The oldest come first, so that the next look finds the rest. A
        request for example data returns the newest records of the site instead, with one request.

        @since TableauDataProvider 1.8
    */
    private list<hash<auto>> fetchCreatedRecords(string path, string result_key, date since) {
        if (AbstractTimestampWatchDataProvider::isExampleRequest()) {
            return fetchAllPages(path, result_key, {"sort": "createdAt:desc"}, DefaultPageSize);
        }
        return fetchAllPages(path, result_key, {
            "filter": "createdAt:gte:" + gmtime(since).format("YYYY-MM-DDTHH:mm:SS") + "Z",
            "sort": "createdAt:asc",
        }, MaxLookRecords);
    }

    #! Fetches the records created at or after the given date
    /** Subclasses must implement this to poll their specific Tableau API endpoint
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

} # namespace TableauDataProvider
