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

    <tt>getJournalList</tt> has no parameter for a date and returns up to three days of entries when it is first called,
    so the class compares the date of each entry with the start itself: the <tt>since</tt> option, or the time of the
    first poll without it.  Older entries raise no event, but the cursor passes them.  The date only counts until the
    journal has been read to its end once: every entry that comes later has a higher <tt>log_id</tt> and is reported,
    whatever its date is, as the clock of the service need not be that of this host.  The start is part of the
    checkpoint; a checkpoint without one, as earlier versions stored it, continues after its cursor without a start.
*/
public class BaseLinkerWatchDataProviderBase inherits BaseLinkerDataProviderBase,
        DataProvider::AbstractOrderedWatchDataProvider {
    private {
        #! Last journal <tt>log_id</tt> seen; BaseLinker returns entries strictly after this value
        softint last_log_id = 0;

        #! The configured start (inclusive), if any
        *date since;

        #! @ref True if the start is the one of the event's action
        bool since_from_action = False;

        #! The start in epoch seconds: older journal entries raise no event
        /** Set by the first poll and not changed after it; not set if a checkpoint without a start was restored
        */
        *int start_secs;

        #! @ref True if the service has reached the start: a later start date of the action does not replace it any more
        /** Set by the first entry after the start, and at once if the start is the time of the first poll.  The dates
            of the entries go on counting until @ref start_passed is set
        */
        bool start_reached = False;

        #! The local time of the first poll, until an answer has given the time of the service
        /** It is stored that the start is still a local time, so that also the first answer after a restart corrects it
        */
        *date local_start;

        #! @ref True if the journal has been read to its end since the start: the date does not count any more
        bool start_passed = False;

        #! @ref True if a checkpoint was restored, which then decides if there is a start
        bool restored = False;
    }

    #! Creates the object with an async REST client
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : BaseLinkerDataProviderBase(rest),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        setSince(options.since);
    }

    #! Creates the object with a connection
    constructor(BaseLinkerRestClient::BaseLinkerRestConnection conn, *hash<auto> options)
            : BaseLinkerDataProviderBase(conn),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        setSince(options.since);
    }

    #! Creates the object with options
    constructor(*hash<auto> options)
            : BaseLinkerDataProviderBase(options),
              AbstractOrderedWatchDataProvider(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        setSince(options.since);
    }

    #! Takes the start from the options of the constructor
    private:internal setSince(*date value) {
        since = value;
        since_from_action = AbstractWatchDataProviderBase::isActionStartDate(value);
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

    #! Refuses in-place connection updates because this provider tracks a per-account journal cursor
    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_POSITION;
    }

    #! Identifies the BaseLinker login by API token (hashed immediately with SHA-256; never stored or logged)
    private *string getWatchAccountIdentityImpl() {
        hash<auto> hdrs = rest.getDefaultHeaders();
        *string tok = hdrs."X-BLToken" ?? hdrs."x-bltoken" ?? rest.getToken();
        return tok.val() ? "baselinker:" + tok : NOTHING;
    }

    #! Resets the journal cursor and the start, so that the next poll begins as the first one did
    private resetWatchPositionImpl() {
        last_log_id = 0;
        remove start_secs;
        remove local_start;
        start_reached = False;
        start_passed = False;
        restored = False;
    }

    #! Returns True if the service refused the stored last_log_id as invalid or expired
    private static bool isPositionRefusedError(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        *int status = arg.status_code ?? arg."response-code";
        if (status == 410) {
            return True;
        }
        if (status == 401 || status == 403 || status == 429 || (status && status >= 500)) {
            return False;
        }
        if (ex.err == "BASELINKER-API-ERROR") {
            *string ec = arg.error_code.typeCode() == NT_STRING ? arg.error_code : NOTHING;
            *string msg = arg.error_message.typeCode() == NT_STRING ? arg.error_message : NOTHING;
            if (ec.val() && ec =~ /^ERROR_(BAD|INVALID|EXPIRED)_.*LOG_ID/i) {
                return True;
            }
            if (msg.val() && msg =~ /last_log_id/i && msg =~ /invalid|expired|not found|too old/i) {
                return True;
            }
        }
        return False;
    }

    #! Returns the configuration that defines which journal scan this provider follows
    /** The lower bound decides where the journal is entered, so changing it defines a different
        scan and must start a new cursor.  The poll interval is excluded: it changes how often the
        same journal is read, not which entries it covers.  The start of an action is excluded, too: it can be
        computed at each start, and the stored positions are from the time when it did not reach the event.

        @since BaseLinkerDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "since": since_from_action ? NOTHING : since,
        };
    }

    #! Restores the journal cursor and the start, if the checkpoint has one
    /** If the action has an earlier start than the one that is stored, the journal is entered again at the new start,
        and the dates of its entries count again.  A later one changes nothing, as it can be computed at each start,
        unless the stored start is a date that is still to come: then the one that the action has now takes its place.
        A start that the service has reached is not still to come, also if the local clock is behind.
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.last_log_id.typeCode() != NT_INT || checkpoint.last_log_id < 0
                || (exists checkpoint.start_secs && checkpoint.start_secs.typeCode() != NT_INT)
                || (map $1, ("start_passed", "start_reached", "start_is_local"),
                    exists checkpoint{$1} && checkpoint{$1}.typeCode() != NT_BOOLEAN)) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid BaseLinker watch checkpoint; expecting version 1, a "
                "non-negative last_log_id, an integer start_secs, and boolean values of start_passed, "
                "start_reached and start_is_local, if any";
        }
        if (exists checkpoint.start_secs && (since_from_action || !exists since)) {
            date stored = 1970-01-01Z + seconds(checkpoint.start_secs);
            *date start = exists since ? 1970-01-01Z + seconds(get_epoch_seconds(since)) : NOTHING;
            bool keep = checkpoint.start_passed || checkpoint.start_reached
                ? !exists start || start >= stored
                : AbstractWatchDataProviderBase::keepsPosition(start, stored, stored);
            if (!keep) {
                # nothing is restored: the first poll takes the start of the action
                logWatchInfo("the journal is entered again: the stored start is %y, the one of the action is %y",
                    stored, start);
                return;
            }
        }
        last_log_id = checkpoint.last_log_id;
        start_secs = checkpoint.start_secs;
        start_passed = checkpoint.start_passed ?? !exists start_secs;
        start_reached = checkpoint.start_reached ?? False;
        if (exists start_secs && checkpoint.start_is_local) {
            # the local clock can have been set back since then
            local_start = min(1970-01-01Z + seconds(start_secs), now_us());
        }
        restored = True;
    }

    #! Durably advances the journal cursor
    private commitCheckpoint(softint log_id) {
        if (log_id < 0) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a negative BaseLinker journal log_id";
        }
        hash<auto> checkpoint = cast<hash>({
            "version": 1,
            "last_log_id": int(log_id),
        });
        if (exists start_secs) {
            checkpoint.start_secs = start_secs;
            if (start_passed) {
                checkpoint.start_passed = True;
            }
            if (start_reached) {
                checkpoint.start_reached = True;
            }
            if (exists local_start) {
                checkpoint.start_is_local = True;
            }
        }
        persistCheckpoint(checkpoint);
        last_log_id = log_id;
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

    #! Fetches the journal entries after the current cursor
    /** Of the entries before the start only the last one is returned: it raises no event, and moves the cursor past all
        of them.  An answer that has only such entries is passed at once, and the next one is read
    */
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        list<auto> entries;
        try {
            entries = readJournal();
            noteWatchPositionSucceeded();
        } catch (hash<ExceptionInfo> ex) {
            if (last_log_id <= 0 || !BaseLinkerWatchDataProviderBase::isPositionRefusedError(ex)
                    || !handleRefusedWatchPosition("BaseLinker journal cursor refused")) {
                rethrow;
            }
            entries = readJournal();
        }
        list<hash<WatchItemInfo>> items = ();
        *hash<WatchItemInfo> last_old;
        foreach hash<auto> entry in (entries) {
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

    #! Returns the entries after the current cursor
    /** @return the entries of the first answer that has one since the start; see fetchWatchItems()
    */
    private:internal list<auto> readJournal() {
        date look = now_us();
        # the look keeps the client that makes the request, whose answer gives the time
        getServiceClockOffset();
        if (!restored && !exists start_secs) {
            # before the request: an entry that is made while it runs is new
            start_secs = get_epoch_seconds(since ?? look);
            if (!exists since) {
                start_reached = True;
                local_start = look;
            }
            # stored at once: after a restart, the entries since then must not count as older ones
            commitCheckpoint(last_log_id);
        }
        list<auto> entries = getJournal(last_log_id);
        if (exists local_start) {
            # before an entry counts as older than the start; stored again, also if the clocks are equal, as a restart
            # must not correct it once more
            start_secs = get_epoch_seconds(local_start + getServiceClockOffset());
            remove local_start;
            commitCheckpoint(last_log_id);
        }
        while (entries) {
            list<auto> wanted = select entries, !isBeforeStart($1);
            if (wanted) {
                if (exists start_secs && !start_passed && !start_reached) {
                    # the service dates an entry after the start; stored before the entry is reported, so that a restart
                    # goes on here
                    start_reached = True;
                    on_error start_reached = False;
                    commitCheckpoint(last_log_id);
                }
                break;
            }
            # one answer need not have all entries: go on after the older ones
            commitCheckpoint(max(map int($1.log_id), entries));
            entries = getJournal(last_log_id);
        }
        if (!entries) {
            passStart(get_epoch_seconds(look + getServiceClockOffset()));
        }
        return entries;
    }

    #! Called when the journal has been read to its end: the date of later entries does not count
    /** A start that is still to come goes on counting

        @param look_secs the time when the look began, in epoch seconds
    */
    private:internal passStart(int look_secs) {
        if (start_passed || !exists start_secs || look_secs < start_secs) {
            return;
        }
        start_passed = True;
        # stored with the cursor; if this fails, the next look does it again
        on_error start_passed = False;
        commitCheckpoint(last_log_id);
    }

    #! Returns @ref True if the journal entry was made before the start
    /** An entry without a usable date is reported: a lost event is worse than one too many
    */
    private bool isBeforeStart(hash<auto> entry) {
        if (start_passed || !exists start_secs) {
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
