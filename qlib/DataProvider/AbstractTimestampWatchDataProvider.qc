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

#! Watch data provider base class for feeds positioned by a record timestamp
/** Most polling watch providers track their position in an upstream feed with a "records changed
    since <i>t</i>" query. This class implements that cursor once on top of the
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

    @par Records without a usable timestamp
    A record whose timestamp field is missing or unparseable has no position in the feed, so it
    cannot be ordered against the cursor and is not dispatched; the fact is logged rather than
    passed over silently. A provider whose feed carries its timestamp or identity somewhere else
    overrides @ref getWatchRecordTimestamp() or @ref getWatchRecordId().

    @par Durability
    The checkpoint format is
    @code{.py}
{
    "version": 1,
    "last_check": <the timestamp of the newest record delivered>,
    "last_ids": (<the IDs delivered at that timestamp>,),
    "choice": <the values that select the records; see getWatchChoiceImpl()>,
    "start_date": <the start date of the action, if it has one>,
}
    @endcode

    The last two keys are there since DataProvider 3.63.  A checkpoint without them is valid.

    Without @ref AbstractWatchDataProviderBase::setCheckpointPersistence() "checkpoint persistence"
    the cursor lives only in memory, and a restart resumes from the provider's start date, or from
    the restart time when no start date was given.

    @since DataProvider 3.6
*/
public class AbstractTimestampWatchDataProvider inherits AbstractOrderedWatchDataProvider {
    private {
        #! the timestamp of the newest record delivered
        date last_check;

        #! the IDs of the records delivered at exactly @ref last_check
        hash<string, bool> last_ids = {};

        #! the configured scan origin, as given to the constructor
        /** Kept separately from @ref last_check, which starts here but then moves with the cursor
            and is replaced wholesale when a checkpoint is restored.  The stream identity must
            report the configured value: reporting the cursor would make the identity change on
            every poll, and reporting the @c now_us() default would make it change on every
            restart — either way the checkpoint would never be found again.

            @since DataProvider 3.6
        */
        *date configured_start_date;

        #! the start date of the action that the provider is made for
        /** It is not part of the stream identity: a trigger has one checkpoint, whatever start date its form has.  The
            date is stored in the checkpoint instead, see @ref restoreCheckpoint().

            @since DataProvider 3.63
        */
        *date action_start_date;
    }

    #! Creates the object
    /** @param poll_interval_secs the polling interval in seconds
        @param start_date do not deliver records earlier than this timestamp; a record at exactly
        this timestamp <i>is</i> delivered, because nothing has been delivered at that position yet.
        When not given, the cursor starts at the current time, so only records that arrive after the
        provider starts are delivered

        @throw WATCH-CHECKPOINT-ERROR the start date is a relative date/time value
    */
    constructor(int poll_interval_secs, *date start_date) : AbstractOrderedWatchDataProvider(poll_interval_secs) {
        configured_start_date = AbstractTimestampWatchDataProvider::getStartDate(start_date);
        last_check = configured_start_date ?? now_us();
    }

    #! Creates the object with the polling interval and the start date of its options
    /** The options are \c poll_interval and \c start_date.  An option that is not given is taken from the values of
        the action that the provider is made for (see @ref DataProviderDataContextHelper), so a trigger works as its
        form says.

        The start date of an action decides where the feed is entered for the first time.  Afterwards the trigger goes
        on at its checkpoint, unless the action gets an earlier start date, or one for the first time: then it goes
        back to that date once.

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

        @since DataProvider 3.63
    */
    constructor(*hash<auto> options, int default_interval_secs, int min_interval_secs)
            : AbstractOrderedWatchDataProvider(options, default_interval_secs, min_interval_secs) {
        configured_start_date = AbstractTimestampWatchDataProvider::getStartDate(options.start_date);
        if (!exists configured_start_date) {
            action_start_date = AbstractTimestampWatchDataProvider::getStartDate(
                DataProviderDataContextHelper::getHash().start_date);
        }
        last_check = configured_start_date ?? action_start_date ?? now_us();
    }

    #! Returns the date/time value of a start date
    /** A text is converted strictly.  A soft conversion makes 1970 of a text that is no date, and the trigger would
        deliver everything that the service has.

        @param value the start date; @ref NOTHING, @ref NULL, and an empty string mean that there is none

        @throw WATCH-CHECKPOINT-ERROR the value is no absolute date/time value and no text with one
    */
    private:internal static *date getStartDate(auto value) {
        if (!exists value || value === NULL || value === "") {
            return;
        }
        *date rv;
        if (value.typeCode() == NT_DATE) {
            rv = value;
        } else if (value.typeCode() == NT_STRING) {
            try {
                rv = date(value);
            } catch (hash<ExceptionInfo> ex) {
                # ex: INVALID-DATE; the error below names the value
            }
        }
        if (!exists rv || !rv.absolute()) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("the watch start date must be an absolute date/time value; got "
                "%y", value);
        }
        return rv;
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

        @since DataProvider 3.63
    */
    private hash<auto> getWatchChoiceImpl() {
        return {};
    }

    #! Returns @ref True if a checkpoint that was stored without a choice is a position in the feed of this provider
    /** Such a checkpoint is from the time before the provider used the values of its action.  The default is
        @ref True, because the position is a time, and it is right also if fewer records are selected now.  Override
        this method in a provider whose choice can select records that the checkpoint does not cover, such as those of
        another account.

        @since DataProvider 3.63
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

    #! @cond nodoc
    #! Restores a timestamp cursor
    /** A valid checkpoint is not used if it belongs to other records or if the action has an earlier start date now;
        see @ref continuesCheckpoint()
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.last_check.typeCode() != NT_DATE || !checkpoint.last_check.absolute()
                || checkpoint.last_ids.typeCode() != NT_LIST) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid timestamp watch checkpoint; expecting version 1, an absolute "
                "last_check date/time value, and a last_ids list";
        }
        hash<string, bool> restored = {};
        foreach auto id in (checkpoint.last_ids) {
            if (id.typeCode() != NT_STRING || !id.val()) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid timestamp watch checkpoint; record IDs must be non-empty "
                    "strings";
            }
            restored{id} = True;
        }
        if (!continuesCheckpoint(checkpoint)) {
            logWatchInfo("the values of the action are other ones than those of the stored position %y; the feed is "
                "entered at %y", checkpoint.last_check, last_check);
            return;
        }
        last_check = checkpoint.last_check;
        last_ids = restored;
    }

    #! Returns @ref True if the provider goes on at the checkpoint
    /** A start date that is the same or a later one than that of the checkpoint does not count: it can be computed at
        each start, such as "a week ago", and the records since the last delivery must not be lost.  An earlier one, or
        the first one, takes the provider back to that date.  A date after the last delivery never skips records.
    */
    private:internal bool continuesCheckpoint(hash<auto> checkpoint) {
        if (!checkpoint.hasKey("choice")) {
            return followsEarlierPosition();
        }
        if (getWatchChoiceImpl() != checkpoint.choice) {
            return False;
        }
        return !exists action_start_date || action_start_date >= checkpoint.last_check
            || (checkpoint.start_date.typeCode() == NT_DATE && action_start_date >= checkpoint.start_date);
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
        persistCheckpoint({
            "version": 1,
            "last_check": record_date,
            "last_ids": keys next_ids,
            "choice": getWatchChoiceImpl(),
        } + (exists action_start_date ? {"start_date": action_start_date} : {}));
        last_check = record_date;
        last_ids = next_ids;
    }

    #! Returns the cycle's candidate records as watch items
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        string ts_field = getTimestampField();
        string id_field = getIdField();
        # both are read once for the log messages below; the values themselves come from the hooks
        list<hash<WatchItemInfo>> items = ();
        foreach hash<auto> record in (fetchRecords(last_check)) {
            if (isStopping()) {
                break;
            }
            *string id = getWatchRecordId(record);
            if (!id.val()) {
                logWatchInfo("watch record without a usable %y identity ignored", id_field);
                continue;
            }
            *date record_date = getWatchRecordTimestamp(record);
            if (!exists record_date) {
                logWatchInfo("watch record %y has no usable %y timestamp, so it has no position in the feed and "
                    "cannot be delivered in order; ignored", id, ts_field);
                continue;
            }
            push items, <WatchItemInfo>{
                "id": id,
                "order_key": record_date,
                "data": record,
            };
        }
        return items;
    }

    #! Returns @ref True if the record lies beyond the durable cursor
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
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
        commitCheckpoint(item.order_key, item.id);
    }
    #! @endcond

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

        @param since the cursor timestamp; returning records at or before it is harmless because the
        template discards them
    */
    abstract private list<hash<auto>> fetchRecords(date since);

    #! Returns the name of the event raised for each new record
    abstract string getEventName();
}
}
