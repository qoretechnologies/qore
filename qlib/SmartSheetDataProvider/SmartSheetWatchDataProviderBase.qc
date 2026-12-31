# -*- mode: qore; indent-tabs-mode: nil -*-

/*  SmartSheetWatchDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

public namespace SmartSheetDataProvider {

#! Base class for Smartsheet polling watch data providers
/** Uses the Smartsheet Events API (GET /events) to poll for changes. Events are fetched
    using a stream position cursor to avoid missing events.

    The first request asks for the events since five minutes before the start, by the clock of the service.  If its
    answer shows that this clock differs by more than a minute from the assumed one, the request is made again with the
    right time, and only the second answer counts.

    The start is stored before the first request, and the trigger goes on from it until the first page has been reported
    completely.  So no event is lost if the first request fails, or if the trigger is stopped or an observer fails while
    the page is reported.

    If the service refuses the stored stream position, the trigger starts again, in the same way.  Its first request
    goes back five minutes on purpose, so an event that was reported before the refusal can be reported once more.
*/
public class SmartSheetWatchDataProviderBase inherits SmartSheetDataProviderBase,
        DataProvider::AbstractWatchDataProviderBase {
    public {
        #! Constructor options for watch providers
        const WatchConstructorOptions = BaseConstructorOptions + {
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to poll for events (seconds)",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum " + MinPollInterval + "s). "
                    "Smartsheet rate limit is 300 requests per minute",
                "default_value": DefaultPollInterval,
            },
            "sheetId": <DataProviderOptionInfo>{
                "display_name": "Sheet ID",
                "short_desc": "Sheet to watch for events",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "The ID of the sheet to watch for events; the events of all sheets are "
                    "reported if it is not set",
                "ref_data": "sheets",
            },
        };
    }

    private {
        #! How long before the start the first request asks for events
        const StartOverlap = 5m;

        #! The first request is repeated if the time of the service differs by more than this from the assumed one
        const StartTolerance = 1m;

        #! Stream position for event cursor
        *string stream_position;

        #! The start of the trigger, until the first page of events has been reported
        *date start;

        #! True if the start is a local time: no answer has given the time of the service yet
        bool start_is_local = False;

        #! Sheet ID to watch (if applicable)
        *string sheet_id;

        #! True if the sheet is the one of the event's action
        bool sheet_from_action = False;

        #! Event type filter
        string event_type;
    }

    #! Creates the object
    constructor(RestClientIo::RestClientIo rest, string event_type, *hash<auto> options)
            : SmartSheetDataProviderBase(rest),
              AbstractWatchDataProviderBase(max(options.poll_interval ?? DefaultPollInterval,
                  MinPollInterval)) {
        self.event_type = event_type;
        self.sheet_id = options.sheetId;
        sheet_from_action = AbstractWatchDataProviderBase::isActionValue("sheetId", sheet_id);
    }

    destructor() {
        stopEventsIntern();
    }

    #! Polls for new events once
    #! The Smartsheet event stream is returned in ascending event order
    /** The stream position is an opaque cursor, so this provider is a documented exemption from the
        shared ordered template (@ref DataProvider::AbstractOrderedWatchDataProvider): there is no
        per-event key to sort or compare against. Events are delivered in the order the stream
        returns them, and the stream position is made durable only once a whole page has been
        delivered.
    */
    string getSourceOrdering() {
        return WSO_ASCENDING;
    }

    #! Restores the event stream position
    #! Returns the configuration that defines which event stream this provider follows
    /** The sheet scopes the events and the event type selects which of them are delivered, so
        either one changing is a different stream and the opaque stream position from the previous
        one cannot be reused.  The poll interval is excluded: it changes how often the same stream
        is read, not what it contains.  The sheet of an action is not here either: the stored positions are from the
        time when it did not reach the event, and the stream has the events of all sheets, so they stay right.

        @since SmartSheetDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "sheet_id": sheet_from_action ? NOTHING : sheet_id,
            "event_type": event_type,
        };
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_POSITION;
    }

    #! Identifies the Smartsheet account via /users/me (user ID) and watched sheet ID
    private *string getWatchAccountIdentityImpl() {
        hash<auto> me = doGet("users/me");
        if (!exists me.id) {
            throw "SMARTSHEET-ERROR", "Smartsheet /users/me did not return a user id";
        }
        return sprintf("smartsheet:%s:%s", string(me.id), sheet_id ?? "");
    }

    #! Resets the in-memory Smartsheet stream position and start so the next poll starts afresh
    private resetWatchPositionImpl() {
        remove stream_position;
        remove start;
        start_is_local = False;
    }

    #! Returns True if the error is a candidate refused-position status (HTTP 400, 404, or 410)
    /** Smartsheet does not document a single error code for an expired or invalid streamPosition.
        On 400/404/410 we probe a fresh start position via GET /events?since=...: if that succeeds,
        the login is healthy and the old position was the problem; if the probe fails, the stored
        position is left untouched.  Auth (401/403), rate-limit (429), 5xx, and network errors always
        keep the position.
    */
    private static bool isCandidatePositionRefusal(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        *int status = arg.status_code ?? arg."response-code";
        return status == 400 || status == 404 || status == 410;
    }

    private restoreCheckpoint(hash<auto> checkpoint) {
        bool has_start = exists checkpoint.start_us;
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || (has_start
                    ? checkpoint.start_us.typeCode() != NT_INT || exists checkpoint.stream_position
                        || (exists checkpoint.start_is_local && checkpoint.start_is_local.typeCode() != NT_BOOLEAN)
                    : checkpoint.stream_position.typeCode() != NT_STRING || !checkpoint.stream_position.val())) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid Smartsheet watch checkpoint; expecting version 1 and either a "
                "non-empty stream_position or an integer start_us, with a boolean start_is_local, if any";
        }
        if (!has_start) {
            stream_position = checkpoint.stream_position;
            return;
        }
        start = 1970-01-01Z + microseconds(checkpoint.start_us);
        start_is_local = checkpoint.start_is_local ?? False;
        if (start_is_local) {
            # the local clock can have been set back since then
            start = min(start, now_us());
        }
    }

    #! Durably stores the start, which counts until the first stream position is stored
    private:internal commitStart(date new_start, bool is_local) {
        hash<auto> checkpoint = cast<hash>({
            "version": 1,
            "start_us": get_epoch_microseconds(new_start),
        });
        if (is_local) {
            checkpoint.start_is_local = True;
        }
        persistCheckpoint(checkpoint);
        start = new_start;
        start_is_local = is_local;
    }

    #! Durably advances the event stream position
    private commitCheckpoint(string next_position) {
        if (!next_position.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist an empty Smartsheet stream position";
        }
        persistCheckpoint({
            "version": 1,
            "stream_position": next_position,
        });
        stream_position = next_position;
        remove start;
        start_is_local = False;
    }

    #! Polls once, advancing the stream position only after the page has been delivered
    /** @note The stream position returned with a page is stored only after every event on that page
        has been raised. Storing it first would skip the whole page if delivery then failed; storing
        it afterwards means a failure re-reads the page, so delivery is at-least-once.
    */
    private pollOnce() {
        try {
            # a start that this look makes is not too old
            bool first = !stream_position.val() && !exists start;
            hash<auto> page;
            try {
                page = readPage();
            } catch (hash<ExceptionInfo> ex) {
                if (first || isRefusedWatchResetPending()
                        || !SmartSheetWatchDataProviderBase::isCandidatePositionRefusal(ex)) {
                    rethrow;
                }
                page = startAgain(ex);
            }
            if (deliverPage(page)) {
                noteWatchPositionSucceeded();
            }
        } catch (hash<ExceptionInfo> ex) {
            if (isStopping()) {
                return;
            }
            log(LoggerLevel::ERROR, "Error polling Smartsheet events: %s",
                log_get_masked_exception_summary(ex));
        }
    }

    #! Returns the next page of events
    private:internal hash<auto> readPage() {
        # since and streamPosition are mutually exclusive per Smartsheet API docs
        if (stream_position.val()) {
            return doGet("events", {"streamPosition": stream_position});
        }
        if (!exists start) {
            # stored before the request, so that a later look or a restart goes on from here if it fails
            commitStart(now_us(), True);
        }
        hash<auto> answer = readFirstPage(start, start_is_local);
        if (start_is_local) {
            commitStart(answer.start, False);
        }
        return answer.page;
    }

    #! Starts the trigger again after the service refused the position or the start, and returns its first page
    /** The position is only given up if a request with a new start succeeds

        @param refusal the error of the service, which is raised if the trigger cannot start again

        @throw THREAD-CANCELLED the thread was cancelled; any other error that ends the thread's work is raised, too
    */
    private:internal hash<auto> startAgain(hash<ExceptionInfo> refusal) {
        *hash<auto> answer;
        try {
            answer = readFirstPage(now_us(), True);
        } catch (hash<ExceptionInfo> ex) {
            # the work of the thread was ended: that says nothing about the service
            if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                rethrow;
            }
            # Login/service is not healthy; keep the stored position and report the refusal
        }
        if (answer.page.nextStreamPosition.typeCode() != NT_STRING || !answer.page.nextStreamPosition.val()
                || !handleRefusedWatchPosition("Smartsheet stream position expired or invalid")) {
            throw refusal.err, refusal.desc, refusal.arg;
        }
        # stored before the page is reported: the refused position is of no use after a restart
        commitStart(answer.start, False);
        return answer.page;
    }

    #! Returns the first page of events since five minutes before the given start, by the time of the service
    /** @param from the start
        @param is_local if the start is a local time

        @return \c page: the answer; \c start: the start by the clock of the service
    */
    private:internal hash<auto> readFirstPage(date from, bool is_local) {
        code get_page = hash<auto> sub (date since) {
            return doGet("events", {
                "since": format_date("YYYY-MM-DDTHH:mm:SS.000Z", since - StartOverlap),
            });
        };
        if (!is_local) {
            return {"page": get_page(from), "start": from};
        }
        date offset = getServiceClockOffset();
        hash<auto> page = get_page(from + offset);
        date known = getServiceClockOffset();
        # otherwise the answer lacks events since the start, or it has events from long before it, also on later pages
        if (known < offset - StartTolerance || known > offset + StartTolerance) {
            page = get_page(from + known);
        }
        return {"page": page, "start": from + known};
    }

    #! Reports the events of a page and then stores the position after it
    /** @return @ref False if polling is being stopped: the stream position stays where it is, so the page is read again
    */
    private:internal bool deliverPage(hash<auto> page) {
        foreach hash<auto> event in (page.data) {
            if (isStopping()) {
                return False;
            }
            # Filter by event type and object type
            if (!matchesEvent(event)) {
                continue;
            }
            # Enrich the event with full object data if possible
            hash<auto> enriched = enrichEvent(event);
            notifyObservers(event_type, enriched);
        }

        # Update stream position for next poll now that the page has been delivered
        if (page.nextStreamPosition) {
            commitCheckpoint(page.nextStreamPosition);
        }
        return True;
    }

    #! Returns whether an event matches this provider's filter
    /** Override in subclasses to filter by specific event/object types.
        Subclasses should call this base method first to check the sheet_id filter.
    */
    private bool matchesEvent(hash<auto> event) {
        # Filter by sheet ID if configured
        if (sheet_id) {
            # For row-level events, sheetId is in additionalDetails
            *string event_sheet_id = event.additionalDetails.sheetId
                ? string(event.additionalDetails.sheetId)
                : NOTHING;
            # For sheet-level events, objectId is the sheet ID
            if (event.objectType == "SHEET") {
                event_sheet_id = string(event.objectId);
            }
            if (event_sheet_id != sheet_id) {
                return False;
            }
        }
        return True;
    }

    #! Enriches an event with full object data
    /** Override in subclasses to fetch full data for the event's object
    */
    private hash<auto> enrichEvent(hash<auto> event) {
        return event;
    }
}

} # namespace SmartSheetDataProvider
