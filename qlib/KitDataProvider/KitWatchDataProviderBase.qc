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

    #! Fetches the subscribers with the given status
    /** Kit returns no date for a status, so the list is compared with the ones of the last looks: a subscriber who is
        missing in two of them in a row is forgotten.  If the list is too long for
        that, only the subscribers that changed since the last look are read from then on, with any status: one that
        has another status now is forgotten, so that it is reported again when it gets the status a second time.
    */
    private list<hash<auto>> fetchSubscribersByStatus(string status) {
        if (last_undated_list != WUR_CHANGED_LIST) {
            list<hash<auto>> rv = fetchAllPages("subscribers", "subscribers", {
                "status": status,
                "sort_field": "id",
                "sort_order": "asc",
            }, isExampleRequest() ? DefaultPageSize : MaxUndatedIds + 1);
            if (rv.size() <= MaxUndatedIds) {
                return rv;
            }
            last_undated_list = WUR_CHANGED_LIST;
            logWatchInfo("there are more than %d subscribers with the status %y; only changed ones are read from now "
                "on", MaxUndatedIds, status);
        }
        # the first look only learns who has the status already
        bool first = !hasKnownUndatedRecords();
        list<hash<auto>> changed = fetchAllPages("subscribers", "subscribers", {
            # Kit documents the parameter by the day
            "updated_after": getScanDate().format("YYYY-MM-DD"),
            "status": first ? status : "all",
            "sort_field": "updated_at",
            "sort_order": "asc",
        }, isExampleRequest() ? DefaultPageSize : NOTHING);
        if (first) {
            return changed;
        }
        # a list that changes while its pages are read can have a subscriber twice: the last state counts
        hash<string, string> states = map {string($1.id): $1.state ?? ""}, changed;
        forgetUndatedRecords(map $1.key, states.pairIterator(), $1.value.val() && $1.value != status);
        return select changed, states{string($1.id)} == status;
    }

    #! Fetches records since the given date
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

} # namespace KitDataProvider
