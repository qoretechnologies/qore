# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShippoDataProvider module definition

/*  ShippoWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShippoDataProvider module
public namespace ShippoDataProvider {

#! Base class for Shippo polling watch data providers
public class ShippoWatchDataProviderBase inherits ShippoDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Maximum number of seen IDs to track before pruning
        const MaxSeenIds = 10000;

        #! The longest range of time of one request
        const MaxQueryRange = 90D;

        #! The age of the oldest objects that the service returns
        const MaxObjectAge = 390D;

        #! The most records of a list that the service cannot select by their time
        const MaxListRecords = 10000;

        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum 30)",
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
    constructor(ShippoRestClient::ShippoRestClientIo rest, *hash<auto> options)
            : ShippoDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval),
                  options.start_date) {
    }

    #! Creates the object with a connection
    constructor(ShippoRestClient::ShippoRestConnection conn, *hash<auto> options)
            : ShippoDataProviderBase(conn),
              AbstractTimestampWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval),
                  options.start_date) {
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

    #! Fetches every record changed at or after the given timestamp
    /** The cursor is passed explicitly rather than read from the base class's state, so that the
        query a cycle issues is derived from the cursor it was given and can be exercised directly.
    */
    private list<hash<auto>> fetchRecords(date since) {
        # the service has no objects that are older, and refuses a time in the future
        # in UTC every day has 24 hours; in another time zone a range can be an hour longer than the service allows
        date now = gmtime(now_us());
        date from = gmtime(max(since, now - MaxObjectAge));
        list<hash<auto>> rv = ();
        while (from <= now) {
            date to = from + MaxQueryRange;
            hash<auto> params = {"object_created_gte": formatWatchTime(from)};
            if (to <= now) {
                params.object_created_lte = formatWatchTime(to);
            }
            rv += fetchAllResults(params);
            from = to;
        }
        return rv;
    }

    #! Returns the records of all pages of the resource
    /** @param params the filter of the request
        @param max_records if given, a list with more records is refused

        @throw WATCH-LIST-ERROR the list has more than \a max_records records
        @throw PAGINATION-LIMIT-ERROR the list has too many pages
    */
    private list<hash<auto>> fetchAllResults(*hash<auto> params, *int max_records) {
        list<hash<auto>> rv = ();
        hash<string, bool> seen_tokens = {};
        int page = 1;
        date look = now_us();
        while (True) {
            hash<auto> response = doGet(getResourcePath(), {"page": page, "results": MaxPageSize} + params);
            if (response.results) {
                rv += response.results;
            }
            if (exists max_records && rv.size() > max_records) {
                throw "WATCH-LIST-ERROR", sprintf("the list for the event %y has more than %d records; the service "
                    "cannot select them by their time, so more cannot be watched", getEventName(), max_records);
            }
            if (!response.next.val()) {
                # the order of the pages is not stated: a new record can be on one that was read already
                return page == 1 ? rv : (select rv, isOlderThanLook($1, look));
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(++page), page);
        }
    }

    #! Returns a time in the form that the service accepts: UTC, as it does not support offsets
    static string formatWatchTime(date dt) {
        return gmtime(dt).format("YYYY-MM-DDTHH:mm:SS.ms") + "Z";
    }

    #! Returns the record field holding the record's position in the feed
    private string getTimestampField() {
        return "object_created";
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        log(LoggerLevel::ERROR, "Error polling %s: %s", getEventName(), log_get_masked_exception_summary(ex));
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        log(LoggerLevel::INFO, "%s", vsprintf(fmt, argv));
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventName(): <DataProviderMessageInfo>{
                "desc": sprintf("A new %s has been detected", getResourceDescription()),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example event data for documentation/testing
    /** Tries to fetch a real record from the API first; falls back to fake example data if no records exist
    */
    private auto getExampleEventDataImpl(string event_id) {
        # Try to get a real record from the API
        try {
            hash<auto> params = {
                "results": 1,
            };
            hash<auto> response = doGet(getResourcePath(), params);
            list<auto> records = response.results ?? ();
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
    /** Subclasses should override to provide resource-specific example fields
    */
    private hash<auto> getFakeExampleData() {
        return {
            getIdField(): "a7d7e9b76b4648c68aef5a70e33e0be3",
            "object_created": "2026-01-30T10:30:00Z",
            "object_updated": "2026-01-30T10:30:00Z",
        };
    }

    #! Returns the API path for this resource
    abstract private string getResourcePath();

    #! Returns the field name for the record ID
    abstract private string getIdField();

    #! Returns the event name for notifications
    abstract private string getEventName();

    #! Returns a human-readable description of the resource
    abstract private string getResourceDescription();

    #! Returns the data type for event data
    /** Subclasses must override to return the specific data type for their resource
    */
    abstract private AbstractDataProviderType getEventDataType();

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return NOTHING;
    }

    private pollOnce(DataProvider::WatchCheckpointCommit commit) {
        runWithRestSnapshot(sub () {
            AbstractTimestampWatchDataProvider::pollOnce(commit);
        });
    }
}

} # namespace ShippoDataProvider
