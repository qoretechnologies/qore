# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BaseLinkerWatchDataProviderBase.qc base class for BaseLinker polling watch data providers

/*  BaseLinkerWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BaseLinkerDataProvider module
public namespace BaseLinkerDataProvider {

#! Shared constructor-option hash for BaseLinker watch providers
/** Adds a polling-interval option and a <tt>since</tt> cursor (date/time) on top of
    the base client/connection options inherited from @ref BaseLinkerDataProviderBase.
*/
public const WatchConstructorOptions = BaseLinkerDataProviderBase::BaseConstructorOptions + {
    "poll_interval": <DataProviderOptionInfo>{
        "display_name": "Poll interval",
        "short_desc": "Polling interval in seconds",
        "type": AbstractDataProviderType::get(SoftIntOrNothingType),
        "desc": "The polling interval in seconds (minimum " + MinPollInterval + ", default "
            + DefaultPollInterval + "). BaseLinker retains journal logs for only 3 days, so "
            "choose an interval well below that; defaults are sized to respect the 100 req/min "
            "rate limit.",
        "default_value": DefaultPollInterval,
    },
    "since": <DataProviderOptionInfo>{
        "display_name": "Since",
        "short_desc": "Only return journal entries from this date/time on",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Report only journal entries from this date/time on. If not provided, the trigger starts "
            "from now and does not report older entries. BaseLinker keeps journal entries for only 3 days; "
            "with an earlier date, the trigger starts with the oldest entry that is still there.",
    },
};

#! Base class for BaseLinker polling watch data providers
/** Polls BaseLinker's <tt>getJournalList</tt> method with a fixed <tt>logs_types</tt> filter
    (provided by the concrete subclass) and a monotonically-increasing <tt>last_log_id</tt>
    cursor. New log entries are emitted as observable events via @ref notifyObservers().

    Subclasses supply the numeric <tt>log_type</tt> code and the event name; everything else
    (polling loop, cursor tracking, deduplication) is handled here.
*/
public class BaseLinkerWatchDataProviderBase inherits BaseLinkerDataProviderBase,
        DataProvider::AbstractOrderedWatchDataProvider {
    private {
        #! Last journal <tt>log_id</tt> seen; only entries with a higher one are read
        /** 0 if the journal has had no entry yet
        */
        softint last_log_id = 0;

        #! True if @ref last_log_id is a position in the journal: restored, or set by an earlier poll
        bool has_position;

        #! Optional date/time lower bound (inclusive) of the entries
        *date since;
    }

    #! Creates the object with an async REST client
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : BaseLinkerDataProviderBase(rest),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        since = options.since;
    }

    #! Creates the object with a connection
    constructor(BaseLinkerRestClient::BaseLinkerRestConnection conn, *hash<auto> options)
            : BaseLinkerDataProviderBase(conn),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        since = options.since;
    }

    #! Creates the object with options
    constructor(*hash<auto> options)
            : BaseLinkerDataProviderBase(options),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        since = options.since;
    }

    #! Destructor
    destructor() {
        stopEventsIntern();
    }

    #! The entries are reported in ascending <tt>log_id</tt> order
    string getSourceOrdering() {
        return WSO_ASCENDING;
    }

    #! Returns the highest journal <tt>log_id</tt> delivered so far or skipped by the first poll
    /** @since BaseLinkerDataProvider 1.0
    */
    softint getLastLogId() {
        return last_log_id;
    }

    #! Returns the configuration that defines which journal scan this provider follows
    /** The lower bound decides where the journal is entered, so changing it defines a different
        scan and must start a new cursor.  The poll interval is excluded: it changes how often the
        same journal is read, not which entries it covers.

        @since BaseLinkerDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "since": since,
        };
    }

    #! Restores the journal cursor
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.last_log_id.typeCode() != NT_INT || checkpoint.last_log_id < 0) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid BaseLinker watch checkpoint; expecting version 1 and a "
                "non-negative last_log_id";
        }
        last_log_id = checkpoint.last_log_id;
        has_position = True;
    }

    #! Durably advances the journal cursor
    private commitCheckpoint(softint log_id) {
        if (log_id < 0) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a negative BaseLinker journal log_id";
        }
        persistCheckpoint({
            "version": 1,
            "last_log_id": int(log_id),
        });
        last_log_id = log_id;
        has_position = True;
    }

    #! Returns the journal entries after the given <tt>log_id</tt>, or all of them with 0
    private list<auto> getJournal(softint log_id) {
        hash<auto> params = cast<hash>({
            "logs_types": (getLogType(),),
        });
        if (log_id > 0) {
            params.last_log_id = log_id;
        }
        # the documentation does not say if the entry with the given ID is part of the answer
        return select (callMethod("getJournalList", params).logs ?? ()), int($1.log_id) > log_id;
    }

    #! Sets the cursor to the newest journal entry, so that only later ones are reported
    /** An empty journal gives the position 0: every entry that comes later is reported.  Entries that come before the
        first poll that succeeds are not reported.

        A long journal can take more requests than the service allows in a minute: the next poll goes on after the last
        entry that was read.  The position is stored at the end only, as a stored one means that the later entries are
        reported.
    */
    private skipJournal() {
        # the documentation does not say that one answer has all entries
        while (*softint log_id = max(map int($1.log_id), getJournal(last_log_id))) {
            last_log_id = log_id;
        }
        commitCheckpoint(last_log_id);
    }

    #! Fetches the journal entries after the current cursor
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        if (!has_position && !exists since) {
            skipJournal();
            return ();
        }
        list<auto> entries = getJournal(last_log_id);
        if (exists since) {
            # the service has no parameter for a start date
            int start = get_epoch_seconds(since);
            while (entries) {
                list<auto> wanted = select entries, !exists $1.date || int($1.date) >= start;
                if (wanted) {
                    entries = wanted;
                    break;
                }
                # one answer need not have all entries: go on after the older ones
                commitCheckpoint(max(map int($1.log_id), entries));
                entries = getJournal(last_log_id);
            }
        }
        list<hash<WatchItemInfo>> items = ();
        foreach hash<auto> entry in (entries) {
            push items, <WatchItemInfo>{
                "id": string(entry.log_id),
                "order_key": int(entry.log_id),
                "data": entry,
            };
        }
        return items;
    }

    #! Returns @ref True if the journal entry lies beyond the cursor
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        return item.order_key > last_log_id;
    }

    #! Raises the event for one journal entry
    private dispatchWatchItem(hash<WatchItemInfo> item, auto payload, list<hash<WatchItemInfo>> superseded) {
        notifyObservers(getEventName(), convertEpochFields(payload));
    }

    #! Durably advances the cursor to the given journal entry
    private advanceWatchCursor(hash<WatchItemInfo> item) {
        commitCheckpoint(item.order_key);
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        log(LoggerLevel::ERROR, "BaseLinker watch %s: poll failed: %s", getEventName(),
            log_get_masked_exception_summary(ex));
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        log(LoggerLevel::INFO, "%s", vsprintf(fmt, argv));
    }

    #! Returns a hash of all supported event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventName(): <DataProviderMessageInfo>{
                "desc": sprintf("Fired when BaseLinker journal log type %d (%s) is emitted",
                    getLogType(), getEventName()),
                "type": new BaseLinkerJournalLogDataType(),
            },
        };
    }

    #! Returns example event data for documentation / flow-builder previews
    private auto getExampleEventDataImpl(string event_id) {
        try {
            # the example data is requested once, without retries
            hash<auto> response = DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
                return callMethod("getJournalList", {
                    "logs_types": (getLogType(),),
                });
            });
            list<auto> logs = response.logs ?? ();
            if (logs) {
                return convertEpochFields(logs[0]);
            }
        } catch (hash<ExceptionInfo> ex) {
            # Fall through to fake example data on API error
        }
        return {
            "log_id": 1000001,
            "log_type": getLogType(),
            "order_id": 123456,
            "object_id": NOTHING,
            "date": now_us(),
        };
    }

    #! Converts BaseLinker journal-log epoch-seconds fields to absolute dates
    private static hash<auto> convertEpochFields(hash<auto> entry) {
        if (exists entry.date && entry.date.typeCode() == NT_INT) {
            entry.date = 1970-01-01Z + seconds(entry.date);
        }
        return entry;
    }

    #! Returns the BaseLinker numeric log_type code for this watch provider
    abstract int getLogType();

    #! Returns the kebab-case event name constant for this watch provider
    abstract string getEventName();
}

} # namespace BaseLinkerDataProvider
