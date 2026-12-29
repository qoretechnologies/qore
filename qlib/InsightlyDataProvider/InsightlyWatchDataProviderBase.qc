# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file InsightlyWatchDataProviderBase.qc Base class for Insightly polling watch data providers

/*  InsightlyWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InsightlyDataProvider module
public namespace InsightlyDataProvider {

#! Base class for Insightly polling watch data providers
public class InsightlyWatchDataProviderBase inherits InsightlyDataProviderBase,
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
        };
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : InsightlyDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval),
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

    #! Returns the record field holding the record's position in the feed
    private string getTimestampField() {
        return "DATE_CREATED_UTC";
    }

    #! Returns the record's position in the feed
    /** Insightly returns the date in UTC without a time zone (<tt>2026-04-01 10:30:00</tt>)
    */
    *date getWatchRecordTimestamp(hash<auto> record) {
        auto val = record{getTimestampField()};
        if (val.typeCode() == NT_STRING && val =~ /:[0-9.]+$/ && val !~ /[+-][0-9]{2}:[0-9]{2}$/) {
            record{getTimestampField()} = val + "Z";
        }
        return AbstractTimestampWatchDataProvider::getWatchRecordTimestamp(record);
    }

    #! Fetches the records that changed after the given date
    /** The service cannot select records by their creation, so the list has older records that changed, too; the next
        look starts at the newest change.  The list can take several requests, so a record that is created in the
        meantime is left to the next look
    */
    list<hash<auto>> fetchRecordsUpdatedAfter(string resource, date since, *int limit) {
        date look = now_us();
        list<hash<auto>> records = InsightlyDataProviderBase::fetchRecordsUpdatedAfter(resource, since,
            limit ?? (isExampleRequest() ? DefaultPageSize : NOTHING));
        *date newest;
        foreach hash<auto> record in (records) {
            # both dates have the same format
            *date updated = getWatchRecordTimestamp({getTimestampField(): record.DATE_UPDATED_UTC});
            if (updated && (!newest || updated > newest)) {
                newest = updated;
            }
        }
        if (newest) {
            setScanDate(newest);
        }
        return select records, isOlderThanLook($1, look);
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

    #! Returns fake example data specific to the resource type
    abstract hash<auto> getFakeExampleData();

    #! Returns the event name for this watch provider
    abstract string getEventName();

    #! Returns the ID field name for this resource
    abstract string getIdField();

    #! Returns the data type for event records
    abstract AbstractDataProviderType getRecordDataType();

    #! Fetches records newer than the given date
    abstract list<hash<auto>> fetchRecords(date last_check);
}

} # namespace InsightlyDataProvider
