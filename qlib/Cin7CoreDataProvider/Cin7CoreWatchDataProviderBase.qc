# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Watch constructor options for Cin7Core polling triggers
public const WatchConstructorOptions = Cin7CoreDataProviderBase::BaseConstructorOptions + {
    "poll_interval": <DataProviderOptionInfo>{
        "display_name": "Poll interval",
        "short_desc": "Polling interval in seconds",
        "type": AbstractDataProviderType::get(SoftIntOrNothingType),
        "desc": "The polling interval in seconds (minimum " + MinPollInterval + ", default " + DefaultPollInterval + ")",
        "default_value": DefaultPollInterval,
    },
    "since": <DataProviderOptionInfo>{
        "display_name": "Since",
        "short_desc": "Return records modified since this date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Only return records modified after this date/time. If not provided, starts from now.",
    },
};

#! Base class for Cin7Core watch/trigger data providers
public class Cin7CoreWatchDataProviderBase inherits Cin7CoreDataProviderBase,
        DataProvider::AbstractWatchDataProviderBase {
    public {
        #! The number of delivered record IDs retained before the set is pruned
        const MaxDeliveredIds = 10000;

        #! The number of IDs dropped when the set is pruned: the ones that were not found for the longest time
        const DeliveredIdPruneCount = 5000;

        #! The number of requests that one poll makes at most: half of the 60 that the service allows in a minute
        const MaxPollRequests = 30;

        #! How long before the start of the last list the next one starts
        /** A change is found also if the clock of this server is up to this time ahead of the one of the service

            @since Cin7CoreDataProvider 1.5
        */
        const ListOverlap = 1m;

        #! Constructor options for watch providers
        const WatchProviderConstructorOptions = WatchConstructorOptions;
    }

    private {
        #! Last poll time for filtering
        date since;

        #! The configured lower bound, as given to the constructor
        /** Kept separately from @ref since, which starts here but then moves with the cursor and is
            replaced wholesale when a checkpoint is restored.  The stream identity must report the
            configured value: reporting the cursor would make the identity change on every poll, and
            reporting the @c now_us() default would make it change on every restart — either way the
            checkpoint would never be found again.
        */
        *date configured_since;

        #! The start date of the action that the provider is made for
        /** It is stored in the checkpoint and is not part of the stream identity; see
            @ref DataProvider::AbstractWatchDataProviderBase::isActionStartDate() "isActionStartDate()"
        */
        *date action_since;

        #! The delivered records: the ID and the change that the record was delivered with
        /** The change is the return value of @ref getRecordChange(); it is an empty string for an ID from a checkpoint
            of an earlier version, which did not store it
        */
        hash<string, string> seen_ids = {};

        #! True if the position comes from an earlier version and no poll has succeeded since
        /** The first poll that succeeds learns the changes of the known records that it finds; after it, each change of
            a known record is reported, also of one that it did not find
        */
        bool learn_changes = False;

        #! The page of the list that the next poll starts with; a list can take more than one poll
        int next_page = 1;

        #! The time when the first page of the list was read
        date list_start;

        #! The number of records in the pages of the list that are done
        int list_count = 0;

        #! The value of @ref list_start for the last list that was read completely
        *date last_list_start;

        #! The number of requests that the current poll may still make
        int requests_left = 0;
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest, *hash<auto> options)
            : Cin7CoreDataProviderBase(rest),
              AbstractWatchDataProviderBase(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
        setStartDate(options.since);
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn, *hash<auto> options)
            : Cin7CoreDataProviderBase(conn),
              AbstractWatchDataProviderBase(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
        setStartDate(options.since);
    }

    #! Creates the object with options
    constructor(*hash<auto> options)
            : Cin7CoreDataProviderBase(options),
              AbstractWatchDataProviderBase(max(options.poll_interval ?? DefaultPollInterval, MinPollInterval)) {
        setStartDate(options.since);
    }

    #! Destructor
    destructor() {
        stopEventsIntern();
    }

    #! Sets the start date; without one, the provider starts from now
    private:internal setStartDate(auto value) {
        *date start_date = AbstractWatchDataProviderBase::getStartDate(value);
        if (AbstractWatchDataProviderBase::isActionStartDate(start_date)) {
            action_since = start_date;
        } else {
            configured_since = start_date;
        }
        since = start_date ?? now_us();
    }

    #! Returns @ref True if the provider has a start date and has not gone on from there yet
    private:internal bool isAtStartDate() {
        *date start_date = configured_since ?? action_since;
        return exists start_date && since == start_date;
    }

    #! Performs a single polling operation
    #! The upstream feed carries no reliable per-record ordering key
    /** Records are deduplicated by ID and change and the cursor is a wall-clock poll boundary, so no ordering
        guarantee can be offered; consumers must not assume that events arrive in source order.

        This provider is a documented exemption from the shared ordered template
        (@ref DataProvider::AbstractOrderedWatchDataProvider) because its API exposes no monotonic
        per-record position to order or checkpoint against. Its cursor is nonetheless durable.
    */
    string getSourceOrdering() {
        return WSO_UNORDERED;
    }

    #! Restores the poll-boundary cursor
    #! Returns the configuration that defines which scan this provider follows
    /** The lower bound decides where the feed is entered, so changing it defines a different scan
        and must start a new cursor.  The poll interval is excluded: it changes how often the same
        feed is polled, not which records it covers.

        @return the lower bound as configured, which is @ref NOTHING when the provider starts from
        the time it was created or from the start date of its action

        @since Cin7CoreDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "since": configured_since,
        };
    }

    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.since.typeCode() != NT_DATE || !checkpoint.since.absolute()
                || checkpoint.seen_ids.typeCode() != NT_LIST) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid watch checkpoint; expecting version 1, an absolute since "
                "date/time value, and a seen_ids list";
        }
        # an earlier version stored the IDs only
        *list<auto> changes;
        if (exists checkpoint.seen_changes) {
            if (checkpoint.seen_changes.typeCode() != NT_LIST
                    || checkpoint.seen_changes.size() != checkpoint.seen_ids.size()
                    || (select checkpoint.seen_changes, $1.typeCode() != NT_STRING)) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid watch checkpoint; seen_changes must be a list with one string "
                    "for each of the seen_ids";
            }
            changes = checkpoint.seen_changes;
        }
        hash<string, string> restored = {};
        foreach auto id in (checkpoint.seen_ids) {
            # an earlier version stored an empty ID for records without an ID
            if (id === "" && !exists changes) {
                continue;
            }
            if (id.typeCode() != NT_STRING || !id.val()) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid watch checkpoint; record IDs must be non-empty strings";
            }
            restored{id} = changes ? changes[$#] : "";
        }
        since = checkpoint.since;
        seen_ids = restored;
        learn_changes = !exists changes;
        # a checkpoint of an earlier version has no start date, as the one of the action was not used; the known records
        # (at most MaxDeliveredIds) stay known, so that they are not reported again
        if (checkpoint.hasKey("start_date")
                && !AbstractWatchDataProviderBase::keepsPosition(action_since, since, checkpoint.start_date)) {
            since = action_since ?? now_us();
        }
    }

    #! Durably advances the poll-boundary cursor
    /** The IDs delivered and their changes are stored with the boundary, because a wall-clock cursor alone cannot
        tell a record that has already been delivered from one that arrived in the same instant.

        @param poll_start the new boundary
        @param delivered the IDs delivered and their changes
        @param learning True if the changes of the IDs are not all known yet (see @ref learn_changes); they are not
        stored then, so that a restart does not end the learning
        @param found the number of records in the list if it was read completely; no ID is dropped otherwise
    */
    private commitCheckpoint(date poll_start, hash<string, string> delivered, bool learning, *int found) {
        if (!poll_start.absolute()) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a relative date/time value as a watch cursor";
        }
        # the IDs of the list just read are kept, however many they are: the next list can have the same records
        if (exists found && delivered.size() > max(MaxDeliveredIds, found)) {
            delivered = dropRecords(delivered, found);
        }
        persistCheckpoint({
            "version": 1,
            "since": poll_start,
            "seen_ids": keys delivered,
            "start_date": action_since,
        } + getCheckpointValues() + (learning ? {} : {"seen_changes": delivered.values()}));
        since = poll_start;
        seen_ids = delivered;
        learn_changes = learning;
    }

    #! Drops up to 5000 IDs that were not found for the longest time
    /** These are the ones least likely to reappear in a future poll window; %Qore hashes keep insertion order, and
        pollOnce() moves each ID that it finds to the end

        @param delivered the IDs delivered and their changes
        @param found the number of records in the list just read

        @return the IDs that remain, and their changes

        @since Cin7CoreDataProvider 1.5
    */
    private hash<string, string> dropRecords(hash<string, string> delivered, int found) {
        return delivered - (keys delivered)[0..(min(DeliveredIdPruneCount, delivered.size() - found) - 1)];
    }

    #! Returns values that a provider stores in its position besides those of this class
    /** @since Cin7CoreDataProvider 1.5
    */
    private hash<auto> getCheckpointValues() {
        return {};
    }

    #! Polls once, advancing the cursor only after every record has been delivered
    /** The list is read page by page.  A poll makes a limited number of requests; if they are not enough, the next poll
        goes on with the same page.

        @note The poll boundary is advanced only once the whole sweep has succeeded. Advancing it after a
        partial sweep would move it past records that were never delivered.
    */
    private pollOnce() {
        # a poll gets half of what the service allows in the time until the next one, as other polls and the steps of
        # automations with the same account need requests, too
        requests_left = min(MaxPollRequests, getPollIntervalSeconds() / 2);
        # after an error, the list is read again from its first page, but a poll that was refused as there were too many
        # requests has not lost its place
        on_error if ($1.arg.typeCode() != NT_HASH || $1.arg.status_code != 429) {
            next_page = 1;
        }
        if (next_page == 1) {
            list_start = now_us();
            list_count = 0;
        }
        hash<auto> page = getPage(next_page);

        hash<string, string> delivered = seen_ids;
        date boundary = since;
        bool learning = learn_changes;
        *int found;
        # also when the sweep ends early: the records delivered so far are not delivered again, and the boundary stays
        # where it is, so that the remaining records are swept again
        on_exit commitCheckpoint(boundary, delivered, learning, found);
        while (True) {
            foreach hash<auto> record in (page.records) {
                if (isStopping() || !reportRecord(record, \delivered)) {
                    return;
                }
            }
            list_count += page.records.size();
            if (page.last) {
                break;
            }
            ++next_page;
            if (requests_left < 1) {
                return;
            }
            page = getPage(next_page);
        }
        found = list_count;
        learning = False;
        # the records can move between the pages while a list with more than one page is read, and one of them can be
        # missed: the next poll reads the same time once more
        boundary = getNextListTime(next_page == 1 ? list_start : (last_list_start ?? since));
        # a start date that is still to come remains the boundary
        if (isAtStartDate()) {
            boundary = max(since, boundary);
        }
        last_list_start = list_start;
        next_page = 1;
    }

    #! Returns the time from which the next list is read
    /** This is @ref ListOverlap before the start of the last list: the clock of this server can be ahead of the one of
        the service, and a change that is made after the list was read can then have a time from before its start.  What
        was found already is known and is not reported again.

        It is not before the time from which the last list was read, as the changes from before the start of the trigger
        are not known.

        @param list_start the time when the last list was started

        @since Cin7CoreDataProvider 1.5
    */
    private date getNextListTime(date list_start) {
        # after the clock was set back, the last list can have been read from a time that is still to come
        return max(min(since, list_start), list_start - ListOverlap);
    }

    #! Reads a page of the list of the provider
    /** @param page the number of the page

        @return a hash with the following keys:
        - \c records: the records of the page
        - \c last: @ref True if it is the last page

        @since Cin7CoreDataProvider 1.5
    */
    private hash<auto> getPage(int page) {
        --requests_left;
        hash<auto> request = getListRequest();
        hash<auto> response = doGet(request.path, request.params + {"Page": page, "Limit": MaxPageSize});
        list<hash<auto>> records = response{request.list} ?? ();
        return {
            "records": records,
            # the service gives the number of all records in the list
            "last": !records || (exists response.Total ? list_count + records.size() >= response.Total
                : records.size() < MaxPageSize),
        };
    }

    #! Delivers a record of the list, if it has not been delivered or has changed since
    /** @param record the record
        @param delivered the IDs delivered and their changes; updated by this method

        @return @ref False if the poll has no requests left to do this; the next poll does it then

        @since Cin7CoreDataProvider 1.5
    */
    private bool reportRecord(hash<auto> record, reference<hash<string, string>> delivered) {
        # a record without an ID is recognized by its contents
        string id = getRecordId(record) ?* getRecordDigest(record);
        string change = getRecordChange(record);
        *string last = delivered{id};
        # the change that an ID of an earlier version was delivered with is not known: it is learned when the record is
        # found in the first list, or in the first one after an earlier start date has taken the provider back
        bool learning = learn_changes || (isAtStartDate() && !exists last_list_start);
        if (!exists last || (last != change && (last || !learning))) {
            notifyObservers(getEventName(), getEventRecord(record));
        }
        # moved to the end: the first IDs are the ones that commitCheckpoint() drops
        remove delivered{id};
        delivered{id} = change;
        return True;
    }

    #! Returns the data of the event for a record of the list
    /** @param record the record

        @since Cin7CoreDataProvider 1.5
    */
    private hash<auto> getEventRecord(hash<auto> record) {
        return record;
    }

    #! Called when a polling error occurs
    private logPollError(hash<ExceptionInfo> ex) {
        @debug(log(LoggerLevel::ERROR, "pollLoop error: %s", log_get_masked_exception_summary(ex)));
    }

    #! Returns the request for the list that the provider reads - override in subclasses
    /** @return a hash with the following keys:
        - \c path: the path of the list
        - \c params: the query parameters, without those for the page
        - \c list: the key of the records in the answer

        @since Cin7CoreDataProvider 1.5
    */
    abstract private hash<auto> getListRequest();

    #! Get the unique ID from a record - override in subclasses
    abstract string getRecordId(hash<auto> record);

    #! Returns the last change of a record: a delivered record is delivered again when it has another one
    /** @param record the record

        @return an empty string: the event of the provider happens to a record once.  Providers for changes return
        @ref getLastChange()

        @since Cin7CoreDataProvider 1.4
    */
    private string getRecordChange(hash<auto> record) {
        return "";
    }

    #! Returns the time of the last change as the service gives it, or a digest of the record if there is none
    /** @param record the record

        @since Cin7CoreDataProvider 1.4
    */
    private string getLastChange(hash<auto> record) {
        return record.LastModifiedOn.val() ? string(record.LastModifiedOn) : getRecordDigest(record);
    }

    #! Returns a digest of the contents of a record
    private string getRecordDigest(hash<auto> record) {
        return SHA256(make_json(record));
    }

    #! Get the event name - override in subclasses
    abstract string getEventName();

    #! Get the event data type - override in subclasses
    abstract AbstractDataProviderType getEventDataType();

    #! Returns the event types supported by this provider
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventName(): <DataProviderMessageInfo>{
                "desc": getDesc(),
                "type": getEventDataType(),
            },
        };
    }

    #! Returns example event data - tries real API data first, falls back to fake data
    private auto getExampleEventDataImpl(string event_id) {
        # Try to get real data from the API first
        try {
            *hash<auto> record = getExampleRecord();
            if (record) {
                return record;
            }
        } catch () {
            # Fall through to fake data
        }
        # Return resource-specific fake data
        return getFakeExampleData();
    }

    #! Returns the data of an event from the first page of the list, if there is any
    /** @since Cin7CoreDataProvider 1.5
    */
    private *hash<auto> getExampleRecord() {
        *hash<auto> record = getPage(1).records[0];
        return record ? getEventRecord(record) : NOTHING;
    }

    #! Returns resource-specific fake example data - override in subclasses
    abstract hash<auto> getFakeExampleData();
}

} # namespace Cin7CoreDataProvider
