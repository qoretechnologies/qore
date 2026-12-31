# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KatanaWatchDataProviderBase.qc Base class for Katana polling watch data providers

/*  KatanaWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License - see COPYING for details
*/

#! Contains all public definitions in the KatanaDataProvider module
public namespace KatanaDataProvider {

#! Base class for Katana polling-based watch data providers.
/** Subclasses provide endpoint, event name, record data type, and (optionally) a target
    status to filter on. The base class runs a poll loop, fetches records since the last
    check, dedupes by ID, fires a \c data event per new/updated record, advances
    \c last_check, and prunes \c seen_ids when it grows beyond 10000 entries.
*/
public class KatanaWatchDataProviderBase inherits KatanaDataProviderBase,
        DataProvider::AbstractTimestampWatchDataProvider {
    public {
        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for new records (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum `" + MinPollInterval
                    + "`, default `" + DefaultPollInterval + "`)",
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

    #! Creates the object with an async REST client and options
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : KatanaDataProviderBase(rest),
              AbstractTimestampWatchDataProvider(
                  max(options.poll_interval ?? DefaultPollInterval, MinPollInterval),
                  options.start_date) {
    }

    #! Destructor — stops the polling thread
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

    #! Returns the event types supported by this provider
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
        }
        return getFakeExampleData();
    }

    #! Default fetch implementation — list endpoint filtered by \c updated_at_min.
    /** Subclasses may override to use different filters (e.g. \c created_at_min for
        watch-new providers, or to add \c status, \c include_deleted, etc).
    */
    list<hash<auto>> fetchRecords(date since) {
        hash<auto> extra = getExtraFetchParams();
        try {
            return fetchRecordsUpdatedAfter(getEndpoint(), since, extra);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::error("Error fetching %s for %s: %s", getEndpoint(), getEventName(),
                log_get_masked_exception_summary(ex));
            return ();
        }
    }

    #! Returns the records changed since the given date that have a value in the given field
    /** The service cannot select records by such a field, so all changed records are read.  If they need more than one
        page, the next look starts at the newest of them, whether it has a value in the field or not; otherwise it
        starts at the last event, because the service does not document that every event counts as a change.  An event
        that comes while the pages are read is left to the next look

        @param field the field that has a value if the event has happened
        @param since the date and time from which changed records are listed
        @param params more query parameters
    */
    private list<hash<auto>> fetchChangedRecordsWith(string field, date since, *hash<auto> params) {
        date look = now_us();
        list<hash<auto>> records = fetchAllPages(getEndpoint(), {
            "updated_at_min": KatanaDataProviderBase::formatUtcIso8601(since),
        } + params, isExampleRequest() ? MaxPageSize : NOTHING);
        if (records.size() > MaxPageSize) {
            date newest = date(records[0].updated_at);
            foreach hash<auto> record in (records) {
                date updated = date(record.updated_at);
                if (updated > newest) {
                    newest = updated;
                }
            }
            setScanDate(newest);
        }
        return select records, $1{field}.val() && isOlderThanLook($1, look);
    }

    #! Returns the timestamp field on records used to advance \c last_check.
    /** Defaults to \c updated_at. Subclasses watching for \c created may override.
    */
    string getTimestampField() {
        return "updated_at";
    }

    #! Returns extra query parameters to send with each fetch (e.g. \c status filter).
    /** Defaults to empty. Subclasses may override.
    */
    hash<auto> getExtraFetchParams() {
        return {};
    }

    #! Returns the ID field name for this resource (defaults to \c id)
    string getIdField() {
        return "id";
    }

    #! Returns the REST endpoint path (without leading slash) for fetching records
    abstract string getEndpoint();

    #! Returns the event name (DPAT_EVENT action_val)
    abstract string getEventName();

    #! Returns the record data type for this event
    abstract AbstractDataProviderType getRecordDataType();

    #! Returns fake example data when the API is unreachable
    abstract hash<auto> getFakeExampleData();

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return NOTHING;
    }

    private pollOnce(DataProvider::WatchCheckpointCommit commit) {
        runWithRestSnapshot(sub () {
            AbstractTimestampWatchDataProvider::pollOnce(commit);
        });
    }
}

} # namespace KatanaDataProvider
