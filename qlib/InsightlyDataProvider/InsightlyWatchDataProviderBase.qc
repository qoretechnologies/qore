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
            "start_date": <DataProviderOptionInfo>{
                "display_name": "Start date",
                "short_desc": "Only report events from this date/time on",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only report events from this date/time on. If not provided, starts from now.",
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

    #! Returns the name of the field with the time when the record was created
    private string getTimestampField() {
        return "DATE_CREATED_UTC";
    }

    #! Returns the time when the record was created
    /** Insightly's dates are in UTC and can come without a time zone
    */
    *date getWatchRecordTimestamp(hash<auto> record) {
        auto val = record{getTimestampField()};
        if (val.typeCode() == NT_STRING && val.val()) {
            try {
                TimeZone utc("UTC");
                record{getTimestampField()} = utc.date(val);
            } catch (hash<ExceptionInfo> ex) {
                # ex: INVALID-DATE; the record has no position in the feed
                return;
            }
        }
        return AbstractTimestampWatchDataProvider::getWatchRecordTimestamp(record);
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
