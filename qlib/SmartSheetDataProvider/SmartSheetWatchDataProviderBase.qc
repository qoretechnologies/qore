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

    #! Resets the in-memory Smartsheet stream position so the next poll starts afresh
    private resetWatchPositionImpl() {
        remove stream_position;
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
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.stream_position.typeCode() != NT_STRING || !checkpoint.stream_position.val()) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid Smartsheet watch checkpoint; expecting version 1 and a "
                "non-empty stream_position";
        }
        stream_position = checkpoint.stream_position;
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
    }

    #! Polls once, advancing the stream position only after the page has been delivered
    /** @note The stream position returned with a page is stored only after every event on that page
        has been raised. Storing it first would skip the whole page if delivery then failed; storing
        it afterwards means a failure re-reads the page, so delivery is at-least-once.
    */
    private pollOnce() {
        try {
            hash<auto> params;
            date look = now_us();
            date offset = getServiceClockOffset();
            # since and streamPosition are mutually exclusive per Smartsheet API docs
            if (stream_position) {
                params.streamPosition = stream_position;
            } else {
                params.since = format_date("YYYY-MM-DDTHH:mm:SS.000Z", look + offset - StartOverlap);
            }

            hash<auto> response = doGet("events", params);
            date known = getServiceClockOffset();
            if (!stream_position && (known < offset - StartTolerance || known > offset + StartTolerance)) {
                # the answer lacks events since the start, or it has events from long before it, also on its next pages
                params.since = format_date("YYYY-MM-DDTHH:mm:SS.000Z", look + known - StartOverlap);
                response = doGet("events", params);
            }

            if (response.data) {
                foreach hash<auto> event in (response.data) {
                    if (isStopping()) {
                        # the stream position stays where it is, so this page is read again
                        return;
                    }
                    # Filter by event type and object type
                    if (!matchesEvent(event)) {
                        continue;
                    }
                    # Enrich the event with full object data if possible
                    hash<auto> enriched = enrichEvent(event);
                    notifyObservers(event_type, enriched);
                }
            }

            # Update stream position for next poll now that the page has been delivered
            if (response.nextStreamPosition) {
                commitCheckpoint(response.nextStreamPosition);
            }
            noteWatchPositionSucceeded();
        } catch (hash<ExceptionInfo> ex) {
            if (isStopping()) {
                return;
            }
            if (stream_position.val() && !isRefusedWatchResetPending()
                    && SmartSheetWatchDataProviderBase::isCandidatePositionRefusal(ex)) {
                # Probe a fresh stream position first: only reset if the login itself works
                *string fresh_pos;
                try {
                    hash<auto> fresh_resp = doGet("events", {
                        "since": format_date("YYYY-MM-DDTHH:mm:SS.000Z", now_us() - 5m),
                    });
                    if (fresh_resp.nextStreamPosition.typeCode() == NT_STRING
                            && fresh_resp.nextStreamPosition.val()) {
                        fresh_pos = fresh_resp.nextStreamPosition;
                    }
                } catch (hash<ExceptionInfo> probe_ex) {
                    # Login/service is not healthy; keep the stored position and report the error below
                }
                if (fresh_pos.val()
                        && handleRefusedWatchPosition("Smartsheet stream position expired or invalid")) {
                    try {
                        commitCheckpoint(fresh_pos);
                        return;
                    } catch (hash<ExceptionInfo> seed_ex) {
                        log(LoggerLevel::ERROR, "Error persisting Smartsheet checkpoint after position reset: %s",
                            log_get_masked_exception_summary(seed_ex));
                        return;
                    }
                }
            }
            log(LoggerLevel::ERROR, "Error polling Smartsheet events: %s",
                log_get_masked_exception_summary(ex));
        }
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
