# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore TallyDataProvider module definition

/* TallyWatchDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the TallyDataProvider module
public namespace TallyDataProvider {
#! Base class for Tally polling watch providers
/** Tally's API gives a form's submissions with the time of each one, but does not state their order, nor whether a
    partial submission keeps its ID and its time when it is completed.  Each poll therefore reads all submissions since
    a time shortly before the newest one that is known, on as many pages as there are, and compares them with those
    that were seen:
    - submissions from before the start, which is the time of the first poll, are not reported.  If the first polls
      fail, the first one that succeeds reports the submissions since the start.  The start is the time of the
      service, if its answers give it; it is only known to the second, so it is set back by the time that the request
      took and the full second of the \c Date header.  If the provider is started again before a poll succeeded, the
      time of the first start is lost
    - submissions that arrive while the provider is stopped are all reported when it is started again with its
      checkpoint
    - a partial submission is reported when it is completed; with \c include_partial, it is also reported when it is
      first seen
    - if a partial submission keeps its time when it is completed, this is seen for up to @ref PartialSubmissionWindow
    - submissions of one poll are reported from the oldest to the newest one
    - a submission that is deleted while a poll reads several pages can move another one to a page that was read
      before; the next poll starts at the same time again and finds it.  If the first poll read several pages, the
      submissions from before the start that the next one finds are not reported either

    @note While a partial submission is not completed, each poll reads all submissions since then again, for up to
    @ref PartialSubmissionWindow, with one request for each @ref MaxPageSize of them.  Tally allows 100 requests a
    minute for an API key, so use a longer polling interval for a form with thousands of submissions a week if Tally
    saves its partial submissions.

    @par Checkpoint
    The checkpoint format is
    @code{.unparsed}
{
    "version": 2,
    "since": <submissions up to this time are not read any more>,
    "completed": <the times of the completed submissions since then by ID>,
    "partial": <the times of the partial submissions since then by ID>,
    "started": <the time of the first poll, only until all submissions from before it were read>,
}
    @endcode
    It is stored after each submission that was reported, so no more than one is reported again after a failure.
    A checkpoint of version 1, which has no times, is ignored: the first poll then only notes which submissions there
    are.
*/
public class TallyWatchDataProviderBase inherits TallyDataProviderBase,
        DataProvider::AbstractWatchDataProviderBase {
    public {
        #! Watch constructor options
        const WatchConstructorOptions = ConstructorOptions + {
            "form_id": <DataProviderOptionInfo>{
                "display_name": "Form ID",
                "short_desc": "The form to watch for submissions",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The ID of the form to watch for new submissions",
            },
            "include_partial": <DataProviderOptionInfo>{
                "display_name": "Include partial submissions",
                "short_desc": "Also report submissions that are not completed",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "If `True`, a partial submission is reported when it is first seen, and again when it is "
                    "completed; if `False`, it is reported only when it is completed",
                "default_value": False,
            },
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "Polling interval in seconds",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Polling interval in seconds (minimum `" + MinPollInterval + "`, default `"
                    + DefaultPollInterval + "`)",
                "default_value": DefaultPollInterval,
            },
        };

        #! How long before the newest known submission each poll starts, for submissions that Tally lists late
        const PollOverlap = 1h;

        #! How long a partial submission is looked for until it is completed; also how far the first poll looks back
        const PartialSubmissionWindow = 7D;

        #! How much the first poll asks for before that, as the clock of the service can be behind the local one
        const MaxClockDifference = 1D;

        #! The most submissions that are remembered; if there are more, the oldest ones are not read any more
        const MaxSeenSubmissions = 10000;

        #! The fields of a submission, and of a response in it, that are dates in the event
        const TimeFields = ("submittedAt", "createdAt", "updatedAt");
    }

    private {
        #! Form ID to watch
        string form_id;

        #! If partial submissions are reported
        bool include_partial;

        #! The time of the first poll, also if it failed; not set when all submissions from before it were read
        *date first_attempt;

        #! @ref True if @ref first_attempt is the local time and not yet that of the service
        bool attempt_is_local = False;

        #! Submissions up to this time are not read any more; not set before the first poll that succeeds
        *date since;

        #! The times of the completed submissions after @ref since by ID
        hash<string, date> completed = {};

        #! The times of the partial submissions after @ref since by ID
        hash<string, date> partial = {};

        #! If the last poll read several pages, so that it can have missed a submission
        bool several_pages = False;

        #! If the current poll repeats the time of the last one, because that one read several pages
        bool repeated = False;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : TallyDataProviderBase(rest),
              AbstractWatchDataProviderBase(TallyWatchDataProviderBase::getPollInterval(options)) {
        setWatchOptions(options);
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options)
            : TallyDataProviderBase(options),
              AbstractWatchDataProviderBase(TallyWatchDataProviderBase::getPollInterval(options)) {
        setWatchOptions(options);
    }

    #! Returns the polling interval in seconds from the options or from the options of the action
    private static int getPollInterval(*hash<auto> options) {
        *softint interval = options.poll_interval ?? DataProviderDataContextHelper::getHash().poll_interval;
        return max(interval ?? DefaultPollInterval, MinPollInterval);
    }

    #! Sets the form and the kinds of submissions from the options or from the options of the action
    private setWatchOptions(*hash<auto> options) {
        *hash<auto> ctx = DataProviderDataContextHelper::getHash();
        form_id = options.form_id ?? ctx.form_id ?? "";
        auto partial_option = options.include_partial ?? ctx.include_partial;
        # "false" and "no" are texts that a soft boolean type would take as True
        include_partial = exists partial_option && parse_boolean(partial_option.toString());
    }

    #! The order in which Tally lists submissions is not documented
    /** Submissions are compared by ID and time, so no ordering guarantee can be offered beyond a single poll.  This
        provider is a documented exemption from the shared ordered template
        (@ref DataProvider::AbstractOrderedWatchDataProvider), because a partial submission can be completed after
        newer ones were reported; its cursor is nonetheless durable.
    */
    string getSourceOrdering() {
        return WSO_UNORDERED;
    }

    #! Returns the configuration that defines which submission stream this provider follows
    /** The form is the stream: submissions are scoped to it, so a different form is a different
        stream and its cursor cannot carry over.  The poll interval is excluded: it changes how
        often the same form is polled, not which submissions it covers.  Partial submissions are part of the
        checkpoint whether they are reported or not, so \c include_partial is excluded too.

        @since TallyDataProvider 1.0
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "form_id": form_id,
        };
    }

    #! Restores the times and IDs of the submissions that were seen
    private restoreCheckpoint(hash<auto> checkpoint) {
        # version 1 has the IDs of submissions, but not their times: polling starts as without a checkpoint
        if (checkpoint.version === 1) {
            return;
        }
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 2) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("invalid Tally watch checkpoint; expecting version 2, got %y",
                checkpoint.version);
        }
        if (!TallyWatchDataProviderBase::isTime(checkpoint.since)) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid Tally watch checkpoint; expecting an absolute date in \"since\"";
        }
        if (exists checkpoint.started && !TallyWatchDataProviderBase::isTime(checkpoint.started)) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid Tally watch checkpoint; expecting an absolute date in "
                "\"started\"";
        }
        hash<string, date> restored_completed = TallyWatchDataProviderBase::restoreTimes(checkpoint, "completed");
        partial = TallyWatchDataProviderBase::restoreTimes(checkpoint, "partial");
        completed = restored_completed;
        since = checkpoint.since;
        first_attempt = checkpoint.started;
    }

    #! Returns the times by submission ID under the given key of a checkpoint
    private static hash<string, date> restoreTimes(hash<auto> checkpoint, string key) {
        auto times = checkpoint{key};
        if (exists times && times.typeCode() != NT_HASH) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("invalid Tally watch checkpoint; expecting a hash in %y", key);
        }
        hash<string, date> rv = {};
        foreach hash<auto> i in (times.pairIterator()) {
            if (!TallyWatchDataProviderBase::isTime(i.value)) {
                throw "WATCH-CHECKPOINT-ERROR", sprintf("invalid Tally watch checkpoint; expecting absolute dates in "
                    "%y", key);
            }
            rv{i.key} = i.value;
        }
        return rv;
    }

    #! Returns @ref True if the value is a point in time
    private static bool isTime(auto value) {
        return value.typeCode() == NT_DATE && value.absolute();
    }

    #! Durably stores which submissions were seen, and then remembers them
    private commitCheckpoint(date since, hash<string, date> completed, hash<string, date> partial, *date started) {
        hash<auto> checkpoint = {
            "version": 2,
            "since": since,
            "completed": completed,
            "partial": partial,
        };
        if (started) {
            checkpoint.started = started;
        }
        persistCheckpoint(checkpoint);
        self.since = since;
        self.completed = completed;
        self.partial = partial;
        first_attempt = started;
    }

    #! Reports the submissions that are new, and the partial submissions that were completed, since the last poll
    /** @note A submission counts as seen only after it has been reported successfully.  The first poll that succeeds
        only notes which submissions there are from before the start.
    */
    private pollOnce() {
        if (!form_id) {
            LoggerWrapper::error("Cannot poll for submissions: form_id not set");
            return;
        }
        date now = now_us();
        if (!exists since && !exists first_attempt) {
            first_attempt = now;
            attempt_is_local = True;
        }
        date start = since ?? (first_attempt - PartialSubmissionWindow);
        # the look keeps the client that makes the request, whose answer gives the time
        getServiceClockOffset();
        list<hash<auto>> submissions = fetchSubmissions(attempt_is_local ? start - MaxClockDifference : start);
        # the time of the service is known now
        date offset = getServiceClockOffset();
        now += offset;
        if (attempt_is_local) {
            first_attempt += offset;
            attempt_is_local = False;
            start = first_attempt - PartialSubmissionWindow;
        }

        hash<string, date> new_completed = completed;
        hash<string, date> new_partial = partial;
        foreach hash<auto> i in (submissions) {
            if (isStopping()) {
                return;
            }
            string id = i.submission.id;
            bool is_completed = i.submission.isCompleted ?? True;
            if (exists new_completed{id} || (!is_completed && exists new_partial{id})) {
                continue;
            }
            # from before the start, unless it is a partial submission of an earlier poll that is completed now
            bool is_old = first_attempt && i.time <= first_attempt && !exists new_partial{id};
            if (is_completed) {
                new_completed{id} = i.time;
                remove new_partial{id};
            } else {
                new_partial{id} = i.time;
            }
            if (!is_old && (is_completed || include_partial)) {
                notifyObservers(getEventName(), TallyWatchDataProviderBase::getEventData(i.submission));
                commitCheckpoint(start, new_completed, new_partial, first_attempt);
            }
        }
        # the list is not complete if polling was stopped while it was read
        if (!isStopping()) {
            finishPoll(now, start, new_completed, new_partial);
        }
    }

    #! Moves the start of the next poll forward, and forgets the submissions before it
    /** After a poll that read several pages, the next poll starts at the same time once more.

        @param now the time when the poll started
        @param start the start of this poll
        @param completed the completed submissions that were seen
        @param partial the partial submissions that were seen
    */
    private finishPoll(date now, date start, hash<string, date> completed, hash<string, date> partial) {
        list<auto> times = sort_descending(completed.values() + partial.values());
        date next = start;
        repeated = several_pages && !repeated;
        # until the first poll was repeated, submissions from before the start can be found that were not seen
        *date started = repeated ? first_attempt : NOTHING;
        if (times) {
            # a time in the future must not hide the submissions until then
            next = min(times[0], now) - PollOverlap;
            # the next poll must find the partial submissions again that may still be completed
            foreach date time in (partial.values()) {
                if (time > now - PartialSubmissionWindow && time <= next) {
                    next = time - 1us;
                }
            }
            next = repeated ? start : max(next, start);
            if (times.size() > MaxSeenSubmissions) {
                next = max(next, times[MaxSeenSubmissions]);
            }
        }
        completed = TallyWatchDataProviderBase::getTimesAfter(next, completed);
        partial = TallyWatchDataProviderBase::getTimesAfter(next, partial);
        if (next != since || completed != self.completed || partial != self.partial || started != first_attempt) {
            commitCheckpoint(next, completed, partial, started);
        }
    }

    #! Returns the submissions after the given time
    private static hash<string, date> getTimesAfter(date start, hash<string, date> times) {
        hash<string, date> rv = {};
        map rv{$1.key} = $1.value, times.pairIterator(), $1.value > start;
        return rv;
    }

    #! Returns all submissions after the given time from the oldest to the newest one
    /** @param start the time; submissions at exactly this time are not returned

        @return a list of hashes with the keys \c time and \c submission

        @throw PAGINATION-LIMIT-ERROR the list has no end
    */
    private list<hash<auto>> fetchSubmissions(date start) {
        string path = sprintf("forms/%s/submissions?filter=all&limit=%d&startDate=%s&page=", form_id, MaxPageSize,
            encode_url(TallyWatchDataProviderBase::formatTime(start), True));
        # by ID, as a submission that arrives meanwhile can move others to the next page
        hash<string, hash<auto>> found = {};
        hash<string, bool> seen_pages();
        int page = 1;
        while (True) {
            AbstractDataProvider::checkPaginationProgress(\seen_pages, string(page), page);
            hash<auto> response = doRestCommand("GET", path + page);
            *list<auto> submissions = response.body.submissions;
            foreach hash<auto> submission in (submissions) {
                *date time = TallyWatchDataProviderBase::getTime(submission.submittedAt);
                # a submission without an ID or a time cannot be compared with others; Tally documents both as given
                if (submission.id && exists time && time > start) {
                    found{submission.id} = {"time": time, "submission": submission};
                }
            }
            if (!submissions || !response.body.hasMore || isStopping()) {
                break;
            }
            ++page;
        }
        several_pages = page > 1;
        return sort(found.values(), int sub (hash<auto> a, hash<auto> b) {
            return a.time <=> b.time;
        });
    }

    #! Returns the given time in UTC in the ISO 8601 form with "Z", which every reader of this standard takes
    private static string formatTime(date time) {
        return gmtime(time).format("YYYY-MM-DDTHH:mm:SS.ms") + "Z";
    }

    #! Returns the point in time that Tally gives as a string, if it is one
    private static *date getTime(auto value) {
        if (value.typeCode() == NT_STRING && value.val()) {
            try {
                value = date(value);
            } catch (hash<ExceptionInfo> ex) {
                return;
            }
        }
        return TallyWatchDataProviderBase::isTime(value) ? value : NOTHING;
    }

    #! Returns a submission with dates where the type of the event has them
    private static hash<auto> getEventData(hash<auto> submission) {
        hash<auto> rv = TallyWatchDataProviderBase::convertTimes(submission);
        if (rv.responses.typeCode() == NT_LIST) {
            rv.responses = map $1.typeCode() == NT_HASH ? TallyWatchDataProviderBase::convertTimes($1) : $1,
                rv.responses;
        }
        return rv;
    }

    #! Returns a submission, or a response in it, with its times as dates
    private static hash<auto> convertTimes(hash<auto> record) {
        hash<auto> rv = {} + record;
        foreach string field in (TimeFields) {
            *date time = TallyWatchDataProviderBase::getTime(record{field});
            if (exists time) {
                rv{field} = time;
            }
        }
        return rv;
    }

    #! Logs an error of a poll
    private logPollError(hash<ExceptionInfo> ex) {
        LoggerWrapper::error("Error polling for %s events: %s", getEventName(), log_get_masked_exception_summary(ex));
    }

    #! Returns example event data
    private auto getExampleEventDataImpl(string event_id) {
        try {
            # the example data is requested once, without retries
            *hash<auto> record = DataProviderRetryUtil::runWithoutRetries(*hash<auto> sub () {
                return doRestCommand("GET", "forms/" + form_id
                    + "/submissions?filter=completed&limit=1").body.submissions[0];
            });
            if (record) {
                return TallyWatchDataProviderBase::getEventData(record);
            }
        } catch () {
        }
        return getFakeExampleData();
    }

    #! Returns fake example data when no real records are available
    private hash<auto> getFakeExampleData() {
        date ts = 2026-04-07T12:00:00Z;
        return {
            "id": "abc123def456",
            "formId": form_id,
            "isCompleted": True,
            "submittedAt": ts,
            "createdAt": ts,
            "updatedAt": ts,
            "responses": (
                {
                    "id": "resp_001",
                    "formId": form_id,
                    "questionId": "q_001",
                    "respondentId": "respondent_001",
                    "submissionId": "abc123def456",
                    "sessionUuid": "550e8400-e29b-41d4-a716-446655440000",
                    "answer": "Example answer",
                    "formattedAnswer": "Example answer",
                    "createdAt": ts,
                    "updatedAt": ts,
                },
            ),
        };
    }

    #! Returns the event types
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        return {
            getEventName(): <DataProviderMessageInfo>{
                "desc": sprintf("Fired when a new form submission is received for form %y", form_id),
                "type": getRecordDataType(),
            },
        };
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_FORM_SUBMISSION;
    }

    #! Returns the record data type
    private AbstractDataProviderType getRecordDataType() {
        return TallySubmissionDataType;
    }
}
}
