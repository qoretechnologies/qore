# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractTimestampWatchDataProvider.qc timestamp-cursor Watch data provider base class

/*  DataProvider Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {

#! What a timestamp watch does with a record that has no usable date
/** @see @ref AbstractTimestampWatchDataProvider::getUndatedRecords() "getUndatedRecords()"

    @since DataProvider 3.70
*/
public enum WatchUndatedRecords : string {
    #! the record is left out and logged: every record of the feed is expected to have a date
    WUR_IGNORE = "ignore",

    #! the record is reported once by its ID; every look lists all records of the feed
    /** An ID that is not in the list any more is forgotten.  An empty list forgets none, because the service can return
        it by mistake, and all records would be new afterwards
    */
    WUR_FULL_LIST = "full-list",

    #! the record is reported once by its ID; a look lists only the records that changed since a date
    /** An ID is remembered after its record has left the list, because a later change of the record that has nothing to
        do with the event brings it back
    */
    WUR_CHANGED_LIST = "changed-list",
}

#! Watch data provider base class for feeds positioned by a record timestamp
/** Most polling watch providers track their position in an upstream feed with a "records changed
    since t" query. This class implements that cursor once on top of the
    @ref AbstractOrderedWatchDataProvider "shared ordered polling template", so a provider only has to
    say how to fetch records and what event to raise.

    The cursor is a timestamp plus the set of record IDs already delivered <b>at exactly that
    timestamp</b>: a record is new when its timestamp is later than the cursor, or equal to it and
    not in the delivered set. The ID set is what makes the cursor safe at its own boundary: a timestamp-only
    cursor either re-delivers every record sharing the boundary timestamp (if the query is
    inclusive) or drops them (if it is exclusive). The ID set is reset whenever the cursor moves to a
    newer timestamp, so it stays small.

    @par Ordering
    Records are dispatched in ascending timestamp order whatever order the upstream API returned
    them in, and the cursor advances only after a record has been dispatched successfully. See
    @ref AbstractOrderedWatchDataProvider for the full sequence.

    @par The clock of the service
    Without a start date, the feed starts at the time of the service, if its answers give it; see
    @ref getServiceClockOffset(). Afterwards the position comes from the records. If the clock of the service is set
    back later, the position stays where it is, and new records that the service dates before it are <b>not</b>
    reported, as they cannot be told from older ones. An error is logged if the clock of the service is more than
    @ref LookMargin behind the time that it should have after the last look; a smaller change is not noticed, and
    neither is one while the trigger does not run. To report such records, give the trigger an earlier start date.

    The time of the service is only known to the second. A start that is not exact lies earlier, never later, so a
    record from the last seconds before the start can be reported, too.

    @par Records without a usable timestamp
    A record whose timestamp field is missing or unparseable has no position in the feed, so it
    cannot be ordered against the cursor and is not dispatched; the fact is logged rather than
    passed over silently. A provider whose feed carries its timestamp or identity somewhere else
    overrides @ref getWatchRecordTimestamp() or @ref getWatchRecordId(). If every record of a look is
    left out, an error is logged once: the records have their date under another name, or none at all.

    @par Feeds without a date
    A provider whose records can have no date overrides @ref getUndatedRecords(). Such a record is
    reported once by its ID, after the records with a date:
    - the first look only learns the IDs that are there, and reports none of them; a start date cannot be
      applied to them;
    - a record whose report fails, and the ones after it, are reported by a later look;
    - a look that cannot list the records changes nothing. So @ref fetchRecords() must throw an exception
      if it cannot return the complete list: a record that is missing in it would look new later;
    - with a list of all records, a record that is missing in two looks in a row is forgotten, and is new when it comes
      back. A look does not count for this if its report failed, or if more than @ref MaxMissingRecords known records
      and more than half of them are missing at once, as in an empty answer; the next look is the first one again;
    - the IDs are stored once after each look that changed them, not after each record. If the host ends in
      the middle of a look, the records without a date that this look has reported are reported again.

    @par Feeds that list more records than the provider reports
    If the service cannot select the records that an event is about, the list has other changed records, too. A
    provider that leaves them out calls @ref setScanDate() with the newest date of all records in the list. Then the
    next look starts there; otherwise the list would get longer with every change until a record is reported.

    @par Durability
    The checkpoint format is
    @code{.py}
{
    "version": 1,
    "last_check": <the timestamp of the newest record delivered>,
    "last_ids": (<the IDs delivered at that timestamp>,),
    "choice": <the values that select the records; see getWatchChoiceImpl()>,
    "start_date": <the start date of the action, if it has one>,
    "undated_ids": (<the known IDs of the records without a date>,),
    "scan_date": <the date from which the next look asks for records, if it is not last_check>,
    "forgotten_id": <the highest forgotten ID, if the IDs ascend>,
}
    @endcode
    \c undated_ids and \c forgotten_id are there only if @ref getUndatedRecords() returns another value than
    @ref WUR_IGNORE; if \c undated_ids is missing then, the next look is a first look: it learns the IDs.
    \c scan_date is there only for such a provider and for one that calls @ref setScanDate().

    \c choice and \c start_date are there since DataProvider 3.70.  A checkpoint without them is valid.

    Without @ref AbstractWatchDataProviderBase::setCheckpointPersistence() "checkpoint persistence"
    the cursor lives only in memory, and a restart resumes from the provider's start date, or from
    the restart time when no start date was given.  When a connection's credentials are replaced
    with those of another account, its records since that timestamp are reported.

    @since DataProvider 3.6
*/
public class AbstractTimestampWatchDataProvider inherits AbstractOrderedWatchDataProvider {
    public {
        #! The number of IDs of records without a date that are remembered after the records have left the list
        /** If @ref hasAscendingIds() returns @ref True, the lowest IDs are forgotten first, and a record with such an
            ID is never reported.

            Otherwise the ones that were learned first are forgotten first, those of the first look in the order of the
            list; an ID that is still in the list is not forgotten. If a forgotten record changes later, it is reported
            as a new one; an error is logged once when the limit is reached.

            @since DataProvider 3.70
        */
        const MaxUndatedIds = 10000;

        #! A look counts if at most this number of known records is missing in the list of all records
        /** If more are missing, and they are more than half of the known ones, the service has probably left them out:
            the look says nothing about the records that are gone; see @ref WUR_FULL_LIST

            If so many records are really gone at once, they stay known: none of them is reported again when it comes
            back, which is the smaller mistake

            @since DataProvider 3.70
        */
        const MaxMissingRecords = 10;

        #! How far a look goes back if a provider returns @ref WUR_CHANGED_LIST
        /** A service can apply the date by the day, in another time zone, leave that day out, or list a change with
            a delay

            @since DataProvider 3.70
        */
        const UndatedOverlap = 2D;

        #! How far a look goes back behind the date that was set with @ref setScanDate()
        /** A record can change while the pages of the list are read, and the clocks can differ

            @since DataProvider 3.70
        */
        const ScanOverlap = 5m;

        #! How much older than the start of a look a record has to be for @ref isOlderThanLook()
        /** The clocks can differ, and a service can list a record a moment after the date that it gives it.  It is less
            than @ref ScanOverlap, so that the next look lists the record again.  The clock of the service counts as set
            back if it is at least this much behind its time in the look before

            @since DataProvider 3.70
        */
        const LookMargin = 1m;

        #! How much earlier the first look asks for records, as the time of the service is not known exactly
        const StartMargin = 5s;
    }

    private {
        #! the timestamp of the newest record delivered
        date last_check;

        #! the IDs of the records delivered at exactly @ref last_check
        hash<string, bool> last_ids = {};

        #! the configured scan origin, as given to the constructor
        /** Kept separately from @ref last_check, which starts here but then moves with the cursor
            and is replaced wholesale when a checkpoint is restored.  The stream identity must
            report the configured value: reporting the cursor would make the identity change on
            every poll, and reporting the @c now() default would make it change on every
            restart — either way the checkpoint would never be found again.

            @since DataProvider 3.6
        */
        *date configured_start_date;

        #! the start date of the action that the provider is made for
        /** It is not part of the stream identity: a trigger has one checkpoint, whatever start date its form has.  The
            date is stored in the checkpoint instead, see @ref restoreCheckpoint().

            @since DataProvider 3.70
        */
        *date action_start_date;

        #! the kind of the list that @ref undated_ids are from; see @ref getUndatedRecords()
        /** @since DataProvider 3.70
        */
        *string last_undated_list;
    }

    private:internal {
        #! the known IDs of the records without a date, oldest first; not set before the first look
        *hash<string, bool> undated_ids;

        #! the highest ID that was removed from @ref undated_ids, if the IDs ascend
        *int forgotten_id;

        #! True if it was logged that a forgotten record can be reported again
        bool forgotten_logged = False;

        #! the date from which the next look asks for records, if it is not the position of the feed
        *date scan_date;

        #! the date that was set with @ref setScanDate() in the current look
        *date look_scan_date;

        #! the time when the current look started
        date look_start;

        #! how far the start of the feed was moved to the clock of the service, in whole seconds
        /** Set from the start until the first look has read its list, if the start is the local time
        */
        *int start_offset;

        #! the time of the service in the last look
        *date last_service_time;

        #! The monotonic time of @ref last_service_time in microseconds
        int last_look_us = 0;

        #! @ref True if the time of the service was not the local one in the last look
        bool last_clock_differed = False;

        #! the IDs of the records without a date that the current look listed
        hash<string, bool> look_ids = {};

        #! True if @ref undated_ids has to be stored
        bool undated_changed = False;

        #! the known IDs that were missing in the last look at a list of all records; see @ref WUR_FULL_LIST
        hash<string, bool> missing_ids = {};

        #! True if it was logged that too many known records are missing at once
        bool missing_logged = False;

        #! True if it was logged that none of the records can be reported
        bool unusable_logged = False;
    }

    #! Creates the object
    /** @param poll_interval_secs the polling interval in seconds
        @param start_date do not deliver records earlier than this timestamp; a record at exactly
        this timestamp <i>is</i> delivered, because nothing has been delivered at that position yet.
        When not given, the cursor starts at the current time truncated to the whole second
        (@ref Qore::now() "now()"), so that a record created in the start second on a service whose
        timestamps have whole-second precision is not dropped; a record created up to one second
        before the start can therefore be delivered.  If the local clock is ahead of the service's
        clock, records created while the service's clock is still behind the start position can be
        missed until the first delivery moves the cursor to a timestamp from the service.  An
        explicit \a start_date is kept with its own precision, including any fractional seconds.  A
        date that is a value of the action that the provider is made for is used as in the other
        constructor

        @throw WATCH-CHECKPOINT-ERROR the start date is no absolute date/time value and no text with one
    */
    constructor(int poll_interval_secs, auto start_date) : AbstractOrderedWatchDataProvider(poll_interval_secs) {
        setStartDate(start_date);
    }

    #! Creates the object with the polling interval and the start date of its options
    /** The options are \c poll_interval and \c start_date.  An option that is not given is taken from the values of
        the action that the provider is made for (see @ref DataProviderDataContextHelper), so a trigger works as its
        form says.

        The start date of an action decides where the feed is entered for the first time.  Afterwards the trigger goes
        on at its checkpoint, unless the action gets an earlier start date, or one for the first time: then it goes
        back to that date once.  As long as the trigger waits for a start date that is still to come, it takes another
        date, also a later one, and starts from now without a date.

        @param options the options that the provider was created with
        @param default_interval_secs the polling interval in seconds if neither the options nor the action have one
        @param min_interval_secs the shortest polling interval in seconds; a shorter one is raised to it

        @throw WATCH-CHECKPOINT-ERROR the start date is no absolute date/time value and no text with one

        @par Example
        @code{.py}
constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
        : AbstractTimestampWatchDataProvider(options, DefaultPollInterval, MinPollInterval) {
}
        @endcode

        @since DataProvider 3.70
    */
    constructor(*hash<auto> options, int default_interval_secs, int min_interval_secs)
            : AbstractOrderedWatchDataProvider(options, default_interval_secs, min_interval_secs) {
        setStartDate(AbstractWatchDataProviderBase::getStartDate(options.start_date)
            ?? DataProviderDataContextHelper::getHash().start_date);
    }

    #! Enters the feed at the given start date, or at the current whole second if there is none
    private:internal setStartDate(auto value) {
        *date start_date = AbstractWatchDataProviderBase::getStartDate(value);
        if (AbstractWatchDataProviderBase::isActionStartDate(start_date)) {
            action_start_date = start_date;
        } else {
            configured_start_date = start_date;
        }
        last_check = start_date ?? now();
        # a date that the user chose is never changed
        start_offset = exists start_date ? NOTHING : 0;
    }

    #! Moves the start of the feed from the local time to the time of the service
    private:internal correctStart() {
        if (!exists start_offset) {
            return;
        }
        # the start stays a whole second: a record of the start second can have a time without a fraction
        int offset = int(floor(getServiceClockOffset().durationMicroseconds() / 1000000.0));
        # only the difference is added, as a provider can have changed the start to the time zone of its records
        int diff = offset - start_offset;
        if (diff) {
            last_check += seconds(diff);
            start_offset = offset;
        }
    }

    #! Logs that the clock of the service was set back since the last look
    /** The position stays where it is: a record that the service dates before it cannot be told from one that was
        reported or passed.
    */
    private:internal checkServiceClock() {
        date service_time = getServiceTime();
        int look_us = clock_get_monotonic_us();
        bool differs = getServiceClockOffset() != 0s;
        # if it was the local time in both looks, only the local clock was set back
        if ((differs || last_clock_differed) && exists last_service_time) {
            date expected = last_service_time + microseconds(look_us - last_look_us);
            if (service_time < expected - LookMargin) {
                logWatchError("%s: the clock of the service was set back: it should be %y after the last look and is "
                    "%y; new records that the service dates before the position %y are not reported", getEventName(),
                    expected, service_time, scan_date && scan_date > last_check ? scan_date : last_check);
            }
        }
        last_look_us = look_us;
        last_service_time = service_time;
        last_clock_differed = differs;
    }

    #! Calls @ref fetchRecords(), and enters the feed at the time of the service in the first look
    private:internal list<hash<auto>> fetchRecordsOfLook() {
        # the client can know the time of the service from an earlier request
        correctStart();
        date asked = getScanDate();
        *int asked_offset = start_offset;
        if (exists start_offset) {
            # so that a difference of the clocks that is not exact does not need a second request; the records from
            # before the start are not reported
            asked -= StartMargin;
        }
        list<hash<auto>> records = fetchRecords(asked);
        correctStart();
        if (exists asked_offset && start_offset < asked_offset - StartMargin.durationSeconds() && !isStopping()) {
            # the local clock is ahead: the list lacks the records since the start
            remove look_scan_date;
            records = fetchRecords(getScanDate());
        }
        if (!isStopping()) {
            remove start_offset;
        }
        checkServiceClock();
        # the next look asks for records from this time on
        look_start += getServiceClockOffset();
        return records;
    }

    #! Returns the configuration that defines which scan this provider follows
    /** The scan origin is the only stream-defining option this template owns: it decides where the
        feed is entered, so changing it defines a different scan and must start a new cursor.  The
        poll interval is deliberately excluded — it changes how often the same scan is polled, not
        which records it covers, so tuning it must not discard the cursor.

        The values of an action are not part of the identity, neither the start date nor a choice: with them, a trigger
        would not find the checkpoint any more that it stored before it used them, and a start date that is computed at
        each start would never find one.  They are stored in the checkpoint; see @ref getWatchChoiceImpl().

        Subclasses that add options selecting <i>which</i> records the feed returns (a filter, a
        folder, an object type) must override this and include them, or a changed filter will resume
        the previous cursor against the new selection and silently skip everything older than it.

        @return the scan origin as configured, which is @ref NOTHING when the provider starts from
        the time it was created

        @since DataProvider 3.6
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "start_date": configured_start_date,
        };
    }

    #! Returns the values of the action that select the records of the feed
    /** The choice is stored in the checkpoint.  A checkpoint with another choice belongs to other records, so it is
        not used, and the provider enters the feed anew.

        Override this method in a provider with an option in the form of its action that selects the records, such as an
        account.  An option that has always been part of @ref getWatchStreamIdentityImpl() stays there.

        @return the values that are chosen; an empty hash if there are none

        @see followsEarlierPosition()

        @since DataProvider 3.70
    */
    private hash<auto> getWatchChoiceImpl() {
        return {};
    }

    #! Returns @ref True if a checkpoint that was stored without a choice is a position in the feed of this provider
    /** Such a checkpoint is from the time before the provider used the values of its action.  The default is
        @ref True, because the position is a time, and it is right also if fewer records are selected now.  Override
        this method in a provider whose choice can select records that the checkpoint does not cover, such as those of
        another account.

        @since DataProvider 3.70
    */
    private bool followsEarlierPosition() {
        return True;
    }

    #! Returns the timestamp of the newest record delivered
    /** @since DataProvider 3.6
    */
    date getLastCheck() {
        return last_check;
    }

    #! Returns the IDs of the records delivered at exactly @ref getLastCheck()
    /** @since DataProvider 3.6
    */
    list<string> getLastIds() {
        return keys last_ids;
    }

    #! Returns the date from which the next look asks for records
    /** This is @ref getLastCheck(), or a later date that was set with @ref setScanDate().

        If @ref getUndatedRecords() returns @ref WUR_CHANGED_LIST, the first look asks for all records, because an old
        one can come into the list later, and the others go back by @ref UndatedOverlap.

        @since DataProvider 3.70
    */
    date getScanDate() {
        if (getUndatedRecords() != WUR_CHANGED_LIST) {
            return scan_date && scan_date > last_check ? scan_date : last_check;
        }
        if (!exists undated_ids) {
            return 1970-01-01Z;
        }
        # not from last_check: records with a date move it on, also if the report of one without a date fails
        return (scan_date ?? last_check) - UndatedOverlap;
    }

    #! @cond nodoc
    #! Performs a single polling operation
    private pollOnce() {
        list<hash<WatchItemInfo>> items = fetchWatchItems();
        # if polling was stopped, the list can be incomplete
        if (isStopping()) {
            return;
        }
        bool reported = False;
        # what was reported is remembered, also if polling is stopped in the middle
        on_exit defer_thread_cancel(sub () { endWatchLook(reported); });
        hash<WatchCycleInfo> info = runWatchCycle(items);
        reported = !info.failed && !info.deferred && !isStopping();
    }

    #! Remembers after a look that listed all records from where the next look has to ask
    /** @param reported @ref True if all new records were reported
    */
    private:internal endWatchLook(bool reported) {
        string undated = getUndatedRecords();
        if (undated == WUR_IGNORE) {
            if (reported && look_scan_date) {
                # a record that changed after the start of the look can be on a page that was read before
                date next = (look_scan_date < look_start ? look_scan_date : look_start) - ScanOverlap;
                if (next > getScanDate()) {
                    scan_date = next;
                    persistCheckpoint(makeCheckpoint(last_check, last_ids));
                }
            }
            return;
        }
        if (!exists undated_ids) {
            if (look_ids) {
                logWatchInfo("%d record(s) without a date were there at the first look; they are not reported",
                    look_ids.size());
            }
            undated_ids = look_ids;
            undated_changed = True;
        }
        # an ID that has left the list can be the last state of a record whose report failed
        if (undated != WUR_FULL_LIST || reported) {
            forgetUndatedIds(undated);
        } else {
            # this look does not count, so there are no two looks in a row
            missing_ids = {};
        }
        if (reported) {
            scan_date = look_start;
        } else if (!scan_date) {
            # the first look learned all IDs, so only records that are newer than the position are missing
            scan_date = last_check;
        }
        if (undated_changed) {
            persistCheckpoint(makeCheckpoint(last_check, last_ids));
            undated_changed = False;
        }
    }

    #! Removes IDs that are not needed any more, or are too many
    private:internal forgetUndatedIds(string undated) {
        hash<string, bool> missing_before = missing_ids;
        missing_ids = {};
        int max_ids = undated == WUR_FULL_LIST ? 0 : MaxUndatedIds;
        int count = undated_ids.size() - max_ids;
        if (count <= 0) {
            return;
        }
        list<string> ids = keys undated_ids;
        if (max_ids && hasAscendingIds() && !(map $1, ids, !isNumber($1))) {
            ids = sort(ids, int sub (string l, string r) { return int(l) <=> int(r); })[0..count - 1];
            forgotten_id = int(ids.last());
        } else {
            ids = (map $1, ids, !look_ids{$1});
            if (undated == WUR_FULL_LIST && !isUndatedListConfirmed()) {
                # a list without most of the known records is a mistake of the service rather than a change; if they
                # were forgotten, the next complete list would report all of them again
                if (ids.size() > MaxMissingRecords && ids.size() * 2 > undated_ids.size()) {
                    if (!missing_logged) {
                        missing_logged = True;
                        logWatchError("%s: %d of %d known records are missing in the list at once; they stay known; "
                            "this is logged once", getEventName(), ids.size(), undated_ids.size());
                    }
                    return;
                }
                # a service can leave a record out once; if it were forgotten then, it would be reported again
                map missing_ids{$1} = True, ids, !missing_before{$1};
                ids = (map $1, ids, missing_before{$1});
            }
            if (max_ids) {
                splice ids, count;
                if (ids && !forgotten_logged) {
                    forgotten_logged = True;
                    logWatchError("%s: more than %d records without a date are known; the first ones are forgotten and "
                        "will be reported again if they change; this is logged once", getEventName(), max_ids);
                }
            }
        }
        if (ids) {
            undated_ids -= ids;
            undated_changed = True;
        }
    }

    #! Returns @ref True if the ID is an integer
    private:internal static bool isNumber(string id) {
        return string(int(id)) == id;
    }

    #! Returns the checkpoint for the given position
    private:internal hash<auto> makeCheckpoint(date record_date, hash<string, bool> ids) {
        hash<auto> rv += {
            "version": 1,
            "last_check": record_date,
            "last_ids": keys ids ?? (),
            "choice": getWatchChoiceImpl(),
        };
        if (exists action_start_date) {
            rv.start_date = action_start_date;
        }
        if (exists undated_ids) {
            rv.undated_ids = keys undated_ids ?? ();
            rv.undated_list = getUndatedRecords();
            if (exists forgotten_id) {
                rv.forgotten_id = forgotten_id;
            }
        }
        if (scan_date) {
            rv.scan_date = scan_date;
        }
        return rv;
    }

    #! Returns the record IDs of a checkpoint as a set
    private:internal static hash<string, bool> getCheckpointIds(list<auto> ids) {
        hash<string, bool> rv = {};
        foreach auto id in (ids) {
            if (id.typeCode() != NT_STRING || !id.val()) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid timestamp watch checkpoint; record IDs must be non-empty "
                    "strings";
            }
            rv{id} = True;
        }
        return rv;
    }

    #! Restores a timestamp cursor
    /** A valid checkpoint is not used if it belongs to other records, if the action has an earlier start date now, or
        if the action has another start date or none while the provider still waits for the stored one; see
        @ref continuesCheckpoint()
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.last_check.typeCode() != NT_DATE || !checkpoint.last_check.absolute()
                || checkpoint.last_ids.typeCode() != NT_LIST) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid timestamp watch checkpoint; expecting version 1, an absolute "
                "last_check date/time value, and a last_ids list";
        }
        if ((exists checkpoint.undated_ids && checkpoint.undated_ids.typeCode() != NT_LIST)
                || (exists checkpoint.scan_date
                    && (checkpoint.scan_date.typeCode() != NT_DATE || !checkpoint.scan_date.absolute()))
                || (exists checkpoint.forgotten_id && checkpoint.forgotten_id.typeCode() != NT_INT)) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid timestamp watch checkpoint; expecting an undated_ids list, an "
                "absolute scan_date date/time value, and an integer forgotten_id, if they are there";
        }
        hash<string, bool> restored = AbstractTimestampWatchDataProvider::getCheckpointIds(checkpoint.last_ids);
        *hash<string, bool> undated;
        if (exists checkpoint.undated_ids) {
            undated = AbstractTimestampWatchDataProvider::getCheckpointIds(checkpoint.undated_ids);
        }
        if (!continuesCheckpoint(checkpoint)) {
            # the known IDs and the scan date are left out as well: the next look is a first one
            logWatchInfo("the values of the action are other ones than those of the stored position %y; the feed is "
                "entered at %y", checkpoint.last_check, last_check);
            return;
        }
        if (exists undated) {
            undated_ids = undated;
            if (checkpoint.undated_list.typeCode() == NT_STRING) {
                last_undated_list = checkpoint.undated_list;
            }
            forgotten_id = checkpoint.forgotten_id;
        }
        scan_date = checkpoint.scan_date;
        last_check = checkpoint.last_check;
        remove start_offset;
        last_ids = restored;
    }

    #! Returns @ref True if the provider goes on at the checkpoint
    private:internal bool continuesCheckpoint(hash<auto> checkpoint) {
        if (!checkpoint.hasKey("choice")) {
            return followsEarlierPosition();
        }
        if (getWatchChoiceImpl() != checkpoint.choice) {
            return False;
        }
        return AbstractWatchDataProviderBase::keepsPosition(action_start_date, checkpoint.last_check,
            checkpoint.start_date);
    }

    #! Durably advances the timestamp cursor
    /** The replacement checkpoint is stored before the in-memory cursor changes, so a persistence
        failure retries the record instead of advancing past it.
    */
    private commitCheckpoint(date record_date, string id) {
        if (!record_date.absolute() || !id.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a timestamp checkpoint with a relative date/time value "
                "or an empty record ID";
        }
        if (record_date < last_check) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("cannot move the watch cursor backwards from %y to %y",
                last_check, record_date);
        }
        hash<string, bool> next_ids = record_date == last_check ? last_ids : {};
        next_ids{id} = True;
        persistCheckpoint(makeCheckpoint(record_date, next_ids));
        last_check = record_date;
        last_ids = next_ids;
    }

    #! Returns the cycle's candidate records as watch items
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        string ts_field = getTimestampField();
        string id_field = getIdField();
        # both are read once for the log messages below; the values themselves come from the hooks
        look_start = now_us();
        look_ids = {};
        remove look_scan_date;
        int left_out = 0;
        list<hash<WatchItemInfo>> items = ();
        # the points in time of the records by their IDs, in microseconds since 1970-01-01Z
        hash<string, hash<string, bool>> seen = {};
        list<hash<auto>> records = fetchRecordsOfLook();
        # after the request: a provider can find out there that the list of all records is too long
        string undated = getUndatedRecords();
        foreach hash<auto> record in (records) {
            if (isStopping()) {
                break;
            }
            *string id = getWatchRecordId(record);
            if (!id.val()) {
                ++left_out;
                logWatchInfo("watch record without a usable %y identity ignored", id_field);
                continue;
            }
            *date record_date = getWatchRecordTimestamp(record);
            if (!exists record_date && undated != WUR_IGNORE) {
                # the first look only learns the IDs, see endWatchLook()
                if (exists undated_ids && !undated_ids{id} && !look_ids{id}
                    && !(exists forgotten_id && isNumber(id) && int(id) <= forgotten_id)) {
                    if (isNewUndatedRecord(record)) {
                        push items, <WatchItemInfo>{
                            "id": id,
                            "order_key": look_start,
                            "data": record,
                        };
                    } else {
                        undated_ids{id} = True;
                        undated_changed = True;
                    }
                }
                look_ids{id} = True;
                if (undated == WUR_FULL_LIST && look_ids.size() > MaxUndatedIds) {
                    throw "WATCH-LIST-ERROR", sprintf("%s: the list has more than %d records without a date; new "
                        "ones can only be found among up to that number of records", getEventName(), MaxUndatedIds);
                }
                continue;
            }
            if (!exists record_date) {
                ++left_out;
                logWatchInfo("watch record %y has no usable %y timestamp, so it has no position in the feed and "
                    "cannot be delivered in order; ignored", id, ts_field);
                continue;
            }
            # a list that is read in pages has a record twice if another one is added between two requests
            string instant = string(get_epoch_seconds(record_date) * 1000000 + get_microseconds(record_date));
            if (seen{id}{instant}) {
                continue;
            }
            seen{id}{instant} = True;
            push items, <WatchItemInfo>{
                "id": id,
                "order_key": record_date,
                "data": record,
            };
        }
        if (left_out && left_out == records.size() && !unusable_logged) {
            unusable_logged = True;
            logWatchError("%s: none of the %d listed record(s) can be reported: no usable ID (default field: %y) or "
                "date (default field: %y); this is logged once", getEventName(), left_out, id_field, ts_field);
        }
        return items;
    }

    #! Returns @ref True if the record lies beyond the durable cursor
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        # of the records without a date, only new ones become items
        if (look_ids{item.id}) {
            return True;
        }
        date record_date = item.order_key;
        if (record_date > last_check) {
            return True;
        }
        if (record_date == last_check) {
            return !last_ids{item.id};
        }
        return False;
    }

    #! Raises the provider's event for one record
    private dispatchWatchItem(hash<WatchItemInfo> item, auto payload, list<hash<WatchItemInfo>> superseded) {
        notifyObservers(getEventName(), payload);
    }

    #! Durably advances the cursor to the given record
    private advanceWatchCursor(hash<WatchItemInfo> item) {
        if (look_ids{item.id}) {
            # stored once after the look, see endWatchLook()
            undated_ids{item.id} = True;
            undated_changed = True;
            return;
        }
        commitCheckpoint(item.order_key, item.id);
    }
    #! @endcond

    #! Returns @ref True if a record without a date is reported when its ID is new
    /** The default is @ref True.  Override this method in a provider whose IDs have a state of the record, and that
        only reports a new state of a record that it knows.  The ID of a record that is not reported is remembered.

        @param record the record as returned by @ref fetchRecords()

        @since DataProvider 3.70
    */
    private bool isNewUndatedRecord(hash<auto> record) {
        return True;
    }

    #! Returns the IDs of the known records without a date
    /** @since DataProvider 3.70
    */
    private list<string> getKnownUndatedIds() {
        return keys undated_ids ?? ();
    }

    #! Returns @ref True if a look has learned the IDs of the records without a date, also if there were none
    /** @since DataProvider 3.70
    */
    private bool hasKnownUndatedRecords() {
        return exists undated_ids;
    }

    #! Forgets known records without a date, so that they are reported again when they are listed the next time
    /** For a provider that sees in the answer of the service that a known record does not belong to the event any more

        @since DataProvider 3.70
    */
    private forgetUndatedRecords(list<string> ids) {
        foreach string id in (ids) {
            if (undated_ids && undated_ids{id}) {
                undated_ids -= id;
                undated_changed = True;
            }
        }
    }

    #! Returns @ref True if a known record that is not in the list of all records is certainly gone
    /** The default is @ref False. A record is only taken for gone if it is missing in two looks in a row that count; a
        look without most of the known records does not count, see @ref MaxMissingRecords.  Override
        this method in a provider that asks the service for the known records that are missing in the list.

        @see @ref WUR_FULL_LIST

        @since DataProvider 3.70
    */
    private bool isUndatedListConfirmed() {
        return False;
    }

    #! Returns the record's stable identity
    /** The default implementation reads @ref getIdField() from the record and converts it to a
        string.

        @param record the record as returned by @ref fetchRecords()

        @return the record's identity, or @ref nothing if the record has none, in which case the
        record is not delivered
    */
    private *string getWatchRecordId(hash<auto> record) {
        auto val = record{getIdField()};
        return exists val ? string(val) : NOTHING;
    }

    #! Returns the record's position in the feed
    /** The default implementation reads @ref getTimestampField() from the record and accepts an
        absolute date/time value or a string that converts to one.

        A relative date/time value is not a position in a feed, and an unparseable string is not one
        either, so both are reported as "no usable timestamp" rather than being turned into an
        ordering key that cannot be compared against the cursor or stored in a checkpoint.

        @param record the record as returned by @ref fetchRecords()

        @return the record's timestamp, or @ref nothing if the record has no usable timestamp, in
        which case the record is not delivered

        @note this method must not throw; an unusable timestamp skips one record, whereas an
        exception here would abort the whole cycle and stall every other record with it
    */
    *date getWatchRecordTimestamp(hash<auto> record) {
        auto val = record{getTimestampField()};
        switch (val.typeCode()) {
            case NT_DATE:
                return val.absolute() ? val : NOTHING;
            case NT_STRING: {
                if (!val.val()) {
                    return;
                }
                date parsed;
                try {
                    parsed = date(val);
                } catch (hash<ExceptionInfo> ex) {
                    # ex: INVALID-DATE; the record simply has no position in the feed
                    return;
                }
                return parsed.absolute() ? parsed : NOTHING;
            }
        }
    }

    #! Sets the date from which the next look has to ask for records
    /** To be called in @ref fetchRecords() by a provider that leaves out records of the list, after the complete list
        was read. The date is used if all records of the look are reported.

        @param newest the newest date of all records in the list, by which the service selects them

        @since DataProvider 3.70
    */
    private setScanDate(date newest) {
        look_scan_date = newest;
    }

    #! Returns @ref True if records are requested for the example data and not for a look
    /** A look needs the complete list, but the example data is one record, so a provider that reads several pages can
        stop after the first one. Example data is requested without retries, a look never is; see
        @ref DataProviderRetryUtil::runWithoutRetries()

        @since DataProvider 3.70
    */
    private static bool isExampleRequest() {
        return DataProviderRetryUtil::retriesSuppressed();
    }

    #! Returns @ref False if the record is so new that the next look has to report it
    /** To be called in @ref fetchRecords() by a provider that needs several requests for its list. A record can come
        into a part of the list that was read already, and a newer one into a part that is read later. If the newer
        one was reported, the position of the feed would be behind the other one, and it would never be reported. So
        the provider leaves out both, and the next look lists both.

        @param record the record as returned by the service
        @param start the local time before the first request; since DataProvider 3.77, the time of the service at that
        moment is used, if it is known (see @ref getServiceClockOffset()), so call the method after the requests

        @return @ref False if the date of the record is later than \a start minus @ref LookMargin; always @ref True for
        the example data, which has no next look

        @since DataProvider 3.70
    */
    private bool isOlderThanLook(hash<auto> record, date start) {
        if (isExampleRequest()) {
            return True;
        }
        *date record_date = getWatchRecordTimestamp(record);
        return !exists record_date || record_date <= start + getServiceClockOffset() - LookMargin;
    }

    #! Logs an error in the feed that no exception was raised for
    /** The default implementation logs it with the logger of the provider

        @param fmt the format string for the message
        @param ... the arguments of the format string

        @since DataProvider 3.70
    */
    private logWatchError(string fmt, ...) {
        if (self instanceof Logger::LoggerWrapper) {
            cast<Logger::LoggerWrapper>(self).error("%s", vsprintf(fmt, argv));
        }
    }

    #! Returns what is done with records that have no usable date
    /** The default is @ref WUR_IGNORE. A record without a date is left out and logged.

        A provider that returns another value has to return the complete list from @ref fetchRecords(), or throw an
        exception: an ID that is missing in a list, although its record is there, makes the record look new later.

        @return one of @ref WatchUndatedRecords

        @since DataProvider 3.70
    */
    private string getUndatedRecords() {
        return WUR_IGNORE;
    }

    #! Returns @ref True if the event is about new records, and new records have higher IDs than old ones
    /** This is used only if more than @ref MaxUndatedIds records without a date are known: then the lowest IDs are
        forgotten, and a record with such an ID is taken for an old one. The IDs have to be integers. Do not return
        @ref True if an old record can become the subject of the event, for example by a change of its status.

        @return @ref False by default

        @since DataProvider 3.70
    */
    private bool hasAscendingIds() {
        return False;
    }

    #! Returns the record field holding the record's position in the feed
    /** The default is \c "created_at"; override in providers whose feed is positioned by a different
        field (ex: \c "updated_at")
    */
    private string getTimestampField() {
        return "created_at";
    }

    #! Returns the record field holding the record's stable identity
    /** The default is \c "id"
    */
    private string getIdField() {
        return "id";
    }

    #! Fetches every record changed at or after the given timestamp
    /** Implementations must follow upstream pagination: a record that is not returned cannot be
        delivered. The order of the returned records does not matter.

        @param since the date returned by @ref getScanDate(); returning records at or before it is harmless
        because the template discards them
    */
    abstract private list<hash<auto>> fetchRecords(date since);

    #! Returns the name of the event raised for each new record
    abstract string getEventName();
}
}
