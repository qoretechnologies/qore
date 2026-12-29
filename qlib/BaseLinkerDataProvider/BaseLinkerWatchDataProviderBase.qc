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
            + DefaultPollInterval + "). BaseLinker keeps its journal for only 3 days, so the interval must "
            "be well below that, and it accepts at most 100 requests a minute.",
        "default_value": DefaultPollInterval,
    },
    "since": <DataProviderOptionInfo>{
        "display_name": "Since",
        "short_desc": "Only report journal entries from this date/time on",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Only report journal entries from this date/time on. If not provided, starts from now.",
    },
};

#! Base class for BaseLinker polling watch data providers
/** Polls BaseLinker's <tt>getJournalList</tt> method with a fixed <tt>logs_types</tt> filter
    (provided by the concrete subclass) and a monotonically-increasing <tt>last_log_id</tt>
    cursor. New log entries are emitted as observable events via @ref notifyObservers().

    Subclasses supply the numeric <tt>log_type</tt> code and the event name; everything else
    (polling loop, cursor tracking, deduplication) is handled here.

    <tt>getJournalList</tt> has no parameter for a date and returns up to three days of entries when it is first called,
    so the class compares the date of each entry with the start itself: the <tt>since</tt> option, or the time of the
    first poll without it.  Older entries raise no event, but the cursor passes them.  The start is part of the
    checkpoint; a checkpoint without one, as earlier versions stored it, continues after its cursor without a start.
*/
public class BaseLinkerWatchDataProviderBase inherits BaseLinkerDataProviderBase,
        DataProvider::AbstractOrderedWatchDataProvider {
    private {
        #! Last journal <tt>log_id</tt> seen; BaseLinker returns entries strictly after this value
        softint last_log_id = 0;

        #! The configured start (inclusive), if any
        *date since;

        #! The start in epoch seconds: older journal entries raise no event
        /** Set by the first poll and not changed after it; not set if a checkpoint without a start was restored
        */
        *int start_secs;

        #! @ref True if a checkpoint was restored, which then decides if there is a start
        bool restored = False;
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

    #! The BaseLinker journal is returned in ascending <tt>log_id</tt> order
    string getSourceOrdering() {
        return WSO_ASCENDING;
    }

    #! Returns the highest journal <tt>log_id</tt> delivered so far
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

    #! Restores the journal cursor and the start, if the checkpoint has one
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.last_log_id.typeCode() != NT_INT || checkpoint.last_log_id < 0
                || (exists checkpoint.start_secs && checkpoint.start_secs.typeCode() != NT_INT)) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid BaseLinker watch checkpoint; expecting version 1, a "
                "non-negative last_log_id, and an integer start_secs, if any";
        }
        last_log_id = checkpoint.last_log_id;
        start_secs = checkpoint.start_secs;
        restored = True;
    }

    #! Durably advances the journal cursor
    private commitCheckpoint(softint log_id) {
        if (log_id < 0) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a negative BaseLinker journal log_id";
        }
        hash<auto> checkpoint = {
            "version": 1,
            "last_log_id": int(log_id),
        };
        if (exists start_secs) {
            checkpoint.start_secs = start_secs;
        }
        persistCheckpoint(checkpoint);
        last_log_id = log_id;
    }

    #! Fetches the journal entries after the current cursor
    /** Of the entries before the start only the last one is returned: it raises no event, and moves the cursor past all
        of them, so that a page of old entries is not read again
    */
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        if (!restored && !exists start_secs) {
            # before the request: an entry that is made while it runs is new
            start_secs = get_epoch_seconds(since ?? now_us());
        }
        hash<auto> params = cast<hash>({
            "logs_types": (getLogType(),),
        });
        if (last_log_id > 0) {
            params.last_log_id = last_log_id;
        }
        hash<auto> response = callMethod("getJournalList", params);
        list<hash<WatchItemInfo>> items = ();
        *hash<WatchItemInfo> last_old;
        foreach hash<auto> entry in (response.logs ?? ()) {
            hash<WatchItemInfo> item = <WatchItemInfo>{
                "id": string(entry.log_id),
                "order_key": int(entry.log_id),
                "data": entry,
            };
            if (isBeforeStart(entry)) {
                if (!last_old || item.order_key > last_old.order_key) {
                    last_old = item;
                }
                continue;
            }
            push items, item;
        }
        if (last_old) {
            push items, last_old;
        }
        return items;
    }

    #! Returns @ref True if the journal entry was made before the start
    /** An entry without a usable date is reported: a lost event is worse than one too many
    */
    private bool isBeforeStart(hash<auto> entry) {
        if (!exists start_secs) {
            return False;
        }
        auto entry_date = entry.date;
        if (entry_date.typeCode() == NT_STRING && entry_date =~ /^[0-9]+$/) {
            entry_date = int(entry_date);
        }
        return entry_date.typeCode() == NT_INT && entry_date > 0 && entry_date < start_secs;
    }

    #! Returns @ref True if the journal entry lies beyond the cursor
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        return item.order_key > last_log_id;
    }

    #! Raises the event for one journal entry, unless it was made before the start
    private dispatchWatchItem(hash<WatchItemInfo> item, auto payload, list<hash<WatchItemInfo>> superseded) {
        if (isBeforeStart(item.data)) {
            return;
        }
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
