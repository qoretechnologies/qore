# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BigCommerceWatchDataProviderBase.qc Base class for BigCommerce polling watch data providers

/*  BigCommerceWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BigCommerceDataProvider module
public namespace BigCommerceDataProvider {

#! Base class for BigCommerce polling watch data providers
public class BigCommerceWatchDataProviderBase inherits BigCommerceDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! The most addresses that are asked for by their IDs in one request
        const MaxIdsInRequest = 50;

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
    constructor(BigCommerceRestClient::BigCommerceRestClientIo rest, *hash<auto> options)
            : BigCommerceDataProviderBase(rest),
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

    #! Returns the store, if the records are known by their IDs
    /** All records of another store would look new, so the provider enters the feed anew.  Records with a date need no
        choice: their position is a time
    */
    private hash<auto> getWatchChoiceImpl() {
        if (getUndatedRecords() == WUR_IGNORE) {
            return {};
        }
        *string store_hash = (rest.getUrl() =~ x/\/stores\/([^\/?]+)/)[0];
        return store_hash ? {"store_hash": store_hash} : {};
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
        # BigCommerce uses different timestamp field names depending on API version
        *string ts = record.date_created ?? record.date_modified
            ?? record.created_time ?? record.updated_time;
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
            # all pages are read, so the longer time is asked for only if the last day has no record
            foreach date period in ((1D, 30D)) {
                list<hash<auto>> records = DataProviderRetryUtil::runWithoutRetries(list<hash<auto>> sub () {
                    return fetchRecords(now_us() - period);
                });
                if (records) {
                    return records[0];
                }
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
            "id": 12345,
            "date_created": "2026-01-30T10:30:00+00:00",
            "date_modified": "2026-01-30T10:30:00+00:00",
        };
    }

    #! Fetches all customer addresses
    /** The addresses have no date, and the API can neither filter nor sort them, so every look reads all of them

        @throw WATCH-LIST-ERROR the list is not complete, or there are more than
        \c MaxUndatedIds addresses
    */
    private list<hash<auto>> fetchCustomerAddresses() {
        list<hash<auto>> rv = ();
        # an address can be on two pages, if the list changes while it is read
        hash<string, bool> ids = {};
        int total = 0;
        int pages = 1;
        for (int page = 1; page <= pages; ++page) {
            hash<auto> response = doGetV3("customers/addresses", {"limit": MaxPageSize, "page": page});
            *hash<auto> pagination = response.meta.pagination;
            if (response.data.typeCode() != NT_LIST || !exists pagination.total) {
                throw "WATCH-LIST-ERROR", sprintf("BigCommerce returned no list of customer addresses with their "
                    "number on page %d", page);
            }
            if (isExampleRequest()) {
                return response.data;
            }
            if (pagination.total < total) {
                # a deleted address moves another one to a page that was read already
                throw "WATCH-LIST-ERROR", "the number of customer addresses changed while they were read; the next "
                    "look reads them again";
            }
            total = pagination.total;
            pages = pagination.total_pages;
            if (total > MaxUndatedIds) {
                throw "WATCH-LIST-ERROR", sprintf("the store has %d customer addresses; BigCommerce returns no date "
                    "for them, so new ones can only be found among up to %d addresses", total, MaxUndatedIds);
            }
            rv += response.data;
            map ids{$1.id} = True, response.data;
        }
        if (ids.size() != total) {
            throw "WATCH-LIST-ERROR", sprintf("BigCommerce listed %d of %d customer addresses; the next look reads "
                "them again", ids.size(), total);
        }
        # if one address is deleted and another one added while the pages are read, the number is right, but an address
        # can be missing; it must not be forgotten, or it would be taken for a new one later
        list<string> missing = map $1, keys getKnownAddresses(), !ids{$1};
        while (missing) {
            list<string> part = extract missing, 0, MaxIdsInRequest;
            hash<auto> response = doGetV3("customers/addresses", {"id:in": part.join(","), "limit": MaxPageSize});
            if (response.data.typeCode() != NT_LIST) {
                throw "WATCH-LIST-ERROR", "BigCommerce returned no list of customer addresses for their IDs";
            }
            rv += response.data;
        }
        return rv;
    }

    #! The addresses that are missing in the list are asked for, see @ref fetchCustomerAddresses()
    private bool isUndatedListConfirmed() {
        return True;
    }

    #! Returns the IDs of the customer addresses that are known from earlier looks
    private hash<string, bool> getKnownAddresses() {
        hash<string, bool> rv = {};
        # the ID of a record can have a part for the content after the ID of the address
        map rv{$1.split("-")[0]} = True, getKnownUndatedIds();
        return rv;
    }

    #! Returns the record ID as a string
    private string getRecordId(hash<auto> record) {
        return string(record.id);
    }

    #! Fetches records created/updated since the given date
    /** Subclasses must implement this to poll their specific BigCommerce API endpoint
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

} # namespace BigCommerceDataProvider
