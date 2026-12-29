# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KitWatchDataProviderBase.qc Base class for Kit polling watch data providers

/*  KitWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KitDataProvider module
public namespace KitDataProvider {

#! Base class for Kit polling watch data providers
public class KitWatchDataProviderBase inherits KitDataProviderBase,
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
    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitDataProviderBase(rest),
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
                "desc": sprintf("Fired when a %s event is detected", getEventName()),
                "type": getRecordDataType(),
            },
        };
    }

    #! Returns example event data for documentation/testing
    private auto getExampleEventDataImpl(string event_id) {
        try {
            # the example data is requested once, without retries
            list<hash<auto>> records = DataProviderRetryUtil::runWithoutRetries(list<hash<auto>> sub () {
                return fetchRecords(now_us() - 30D);
            });
            if (records) {
                return records[0];
            }
        } catch () {
        }
        return getFakeExampleData();
    }

    #! Returns fake example data when no real records are available
    private hash<auto> getFakeExampleData() {
        return {
            "id": "12345",
            "created_at": "2026-01-30T10:30:00Z",
        };
    }

    #! Returns the timestamp field to use for deduplication
    /** Override in subclasses that use <tt>updated_after</tt> instead of <tt>created_after</tt> */
    private string getTimestampField() {
        return "created_at";
    }

    #! Fetches subscribers in the order of the given date field, the oldest one first
    /** Kit can list a subscriber late, when a later one is there already.  If the later one was reported, the position
        of the feed would be behind the other one, so the subscribers of the last minutes are left to a later look

        @param field the field with the date of the event
        @param params more query parameters
        @param limit the maximum number of subscribers to return
    */
    private list<hash<auto>> fetchSubscribersByDate(string field, hash<auto> params, *int limit) {
        date look = now_us() - MaxListDelay;
        return select fetchAllPages("subscribers", "subscribers", params + {
            "sort_field": field,
            "sort_order": "asc",
        }, limit), isOlderThanLook($1, look);
    }

    #! Fetches all subscribers with the given status that changed since the given date, the last change last
    /** @param status the status of the subscribers
        @param since the date; Kit documents the parameter by the day
    */
    private list<hash<auto>> fetchChangedSubscribers(string status, date since) {
        return fetchAllPages("subscribers", "subscribers", {
            "updated_after": since.format("YYYY-MM-DD"),
            "status": status,
            "sort_field": "updated_at",
            "sort_order": "asc",
        }, isExampleRequest() ? DefaultPageSize : NOTHING);
    }

    #! Fetches records since the given date
    abstract private list<hash<auto>> fetchRecords(date since);

    #! Returns the event name for notifications
    abstract private string getEventName();

    #! Returns the data type for event records
    abstract private AbstractDataProviderType getRecordDataType();
}

} # namespace KitDataProvider
