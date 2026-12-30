# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ApolloWatchDataProviderBase.qc Base class for Apollo polling watch data providers

/*  ApolloWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ApolloDataProvider module
public namespace ApolloDataProvider {

#! Base class for Apollo polling watch data providers
public class ApolloWatchDataProviderBase inherits ApolloDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! The most pages that a search of the service has: 50,000 records with 100 records per page
        const MaxSearchPages = 500;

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
                "short_desc": "Only detect records created at or after this date",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only detect records created at or after this date/time",
            },
        };
    }

    #! Creates the object with a REST client
    constructor(ApolloRestClient::ApolloRestClientIo rest, *hash<auto> options)
            : ApolloDataProviderBase(rest),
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
            "created_at": "2026-01-30T10:30:00.000Z",
            "updated_at": "2026-01-30T10:30:00.000Z",
        };
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
    }

    #! Returns the records of a search whose time is at or after the given time
    /** The service has no filter by the time, so the records are read with the newest first, until a whole page is
        older.  A single older record, or a record without a time, does not end the search.

        @param method the HTTP method of the search
        @param path the path of the search
        @param key the key of the records in the response
        @param sort_field the name of the time for the service's parameter \c sort_by_field; the order is always
        requested, as the default order is not stated for every search
        @param since the earliest time

        @throw WATCH-LIST-ERROR the service has more than @ref MaxSearchPages pages of newer records; as nothing is
        returned then, no record is skipped
    */
    private list<hash<auto>> fetchRecordsSince(string method, string path, string key, string sort_field,
            date since) {
        list<hash<auto>> rv = ();
        int page = 1;
        while (True) {
            hash<auto> params = {
                "sort_by_field": sort_field,
                "sort_ascending": False,
                "page": page,
                "per_page": DefaultPageSize,
            };
            hash<auto> response = method == "GET" ? doGet(path, params) : doRestRequest(method, path, params);
            list<hash<auto>> records = response{key} ?? ();
            int newer = 0;
            int older = 0;
            foreach hash<auto> record in (records) {
                *date ts = getRecordTimestamp(record);
                if (!exists ts) {
                    continue;
                }
                if (ts >= since) {
                    push rv, record;
                    ++newer;
                } else {
                    ++older;
                }
            }
            if (isExampleRequest() || records.size() < DefaultPageSize || (older && !newer)) {
                break;
            }
            if (++page > MaxSearchPages) {
                throw "WATCH-LIST-ERROR", sprintf("%s: Apollo lists at most %d records of a search, and there are more "
                    "since %s; a new trigger with a later start date can go on", getEventName(),
                    MaxSearchPages * DefaultPageSize, since.format("YYYY-MM-DD HH:mm:SS Z"));
            }
        }
        return rv;
    }

    #! Fetches records created/updated since the given date
    /** Subclasses must implement this to poll their specific Apollo API endpoint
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

} # namespace ApolloDataProvider
