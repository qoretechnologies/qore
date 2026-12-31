# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FreshBooksDataProvider module definition

/*  FreshBooksWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! Base class for FreshBooks polling watch data providers
public class FreshBooksWatchDataProviderBase inherits FreshBooksDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Maximum number of seen IDs to track before pruning
        const MaxSeenIds = 10000;

        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "account_id": <DataProviderOptionInfo>{
                "display_name": "Account ID",
                "short_desc": "FreshBooks account ID",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The account to watch. Without an ID the event uses the account of the connection.",
                "ref_data": "accounts",
            },
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum 30)",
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

    private {
        #! The account ID for the watched resource; if not set, the account ID configured in the REST client is used
        /** The ID is kept in the provider and passed to @ref accountPath() for each request, because the REST client
            can be shared with other providers
        */
        *string watch_account_id;
    }

    #! Creates the object with a REST client
    constructor(FreshBooksRestClient::FreshBooksRestClientIo rest, *hash<auto> options)
            : FreshBooksDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(options, DefaultPollInterval, MinPollInterval) {
        auto account_id = DataProviderDataContextHelper::getOptions(WatchConstructorOptions, options).account_id;
        if (account_id.val()) {
            watch_account_id = account_id.toString();
        }
        # only the start: a stored position comes from a record, so it is on FreshBooks' clock already
        last_check = getFreshBooksTime(last_check);
    }

    #! Returns the account to watch, if one is chosen
    /** Another account has other records, so the provider enters the feed anew
    */
    private hash<auto> getWatchChoiceImpl() {
        return watch_account_id ? {"account_id": watch_account_id} : {};
    }

    #! Returns @ref True unless the REST client has another account than the chosen one
    /** The triggers watched the account of the REST client before they used the one of their form
    */
    private bool followsEarlierPosition() {
        *string client_account_id = rest.getAccountId();
        return !client_account_id.val() || !watch_account_id || client_account_id == watch_account_id;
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

    #! Returns the date that is read from a record that FreshBooks creates at the given time
    /** FreshBooks gives the dates of its records as text in New York time, without a time zone, and the text is read
        as a local time

        @throw TZINFO-ERROR the host has no time zone data for New York
    */
    private static date getFreshBooksTime(date time) {
        return date(new TimeZone("America/New_York").date(time).format("YYYY-MM-DD HH:mm:SS"));
    }

    #! Fetches every record changed at or after the given timestamp
    /** The list can take several requests, so a record that is created in the meantime is left to the next look
    */
    private list<hash<auto>> fetchRecords(date since) {
        # the dates of the records are on FreshBooks' clock, too
        date look = getFreshBooksTime(now_us());
        hash<auto> params = getQueryParams();
        list<hash<auto>> rv = ();
        int page = 1;
        hash<string, bool> seen_pages = {};
        while (True) {
            AbstractDataProvider::checkPaginationProgress(\seen_pages, string(page), page);
            params.page = page;
            hash<auto> response = doGet(getResourcePath(), params);
            if (response{getResourceKey()}) {
                rv += response{getResourceKey()};
            }
            if (page >= (response.pages ?? 1)) {
                break;
            }
            ++page;
        }
        return select rv, isOlderThanLook($1, look);
    }

    #! A record without a <tt>created_at</tt> date is reported by its ID
    /** The dates that the other records have in its place (<tt>date</tt>, <tt>create_date</tt>) are days that the user
        enters
    */
    private string getUndatedRecords() {
        return WUR_CHANGED_LIST;
    }

    #! FreshBooks numbers its records
    /** Its documentation does not say that the numbers ascend; so nothing depends on it up to
        \c MaxUndatedIds records
    */
    private bool hasAscendingIds() {
        return True;
    }

    #! Returns the record's identity using the provider's own accessor
    private *string getWatchRecordId(hash<auto> record) {
        return getRecordId(record);
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        log(LoggerLevel::ERROR, "Error polling %s: %s", getEventName(), log_get_masked_exception_summary(ex));
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        log(LoggerLevel::INFO, "%s", vsprintf(fmt, argv));
    }

    #! Returns query parameters for the poll request
    /** Subclasses can override to provide resource-specific query parameters
    */
    private hash<auto> getQueryParams() {
        hash<auto> params;
        params."per_page" = DefaultPageSize;
        # by the day of the last change; the date of a payment or an expense can be long before it was entered
        params."search[updated_min]" = format_date("YYYY-MM-DD", getScanDate());
        return params;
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
    /** Tries to fetch a real record from the API first; falls back to fake example data if no records exist
    */
    private auto getExampleEventDataImpl(string event_id) {
        # Try to get a real record from the API
        try {
            hash<auto> params = {
                "per_page": 1,
                "page": 1,
            };
            # the example data is requested once, without retries
            hash<auto> response = DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
                return doGet(getResourcePath(), params);
            });
            list<auto> records = response{getResourceKey()} ?? ();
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
            "id": 123456,
            "created_at": "2026-01-30 10:30:00",
            "updated": "2026-01-30 10:30:00",
        };
    }

    #! Returns the API path for this resource
    abstract private string getResourcePath();

    #! Returns the key in the response containing the records
    abstract private string getResourceKey();

    #! Returns the record ID as a string
    abstract private string getRecordId(hash<auto> record);

    #! Returns the event name for notifications
    abstract private string getEventName();

    #! Returns the data type for event records
    /** Subclasses must override to return the resource-specific record data type
    */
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

} # namespace FreshBooksDataProvider
