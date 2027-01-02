# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GmailDataProvider module definition

/* GmailMessageWatchDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GmailDataProvider module
public namespace GmailDataProvider {
#! Shares message polling and retrieval between the Gmail message and attachment watches
public class GmailMessageWatchDataProviderBase inherits GoogleDataProvider::GoogleDataProviderBase,
        DataProvider::AbstractOrderedWatchDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "delete_messages": <DataProviderOptionInfo>{
                "display_name": "Delete messages?",
                "short_desc": "Permanently delete each matched message once its event has been handled?",
                "type": (AbstractDataProviderTypeMap."bool",),
                "desc": "Permanently delete each matched message once its event has been handled?\n\n"
                    "The message is deleted after its event has been raised **and every event handler has "
                    "returned without an exception**. A handler that does its work in the delivery thread is "
                    "therefore covered: if it fails, the watch cursor does not advance, the message is not "
                    "deleted, and the same message is delivered again on the next polling cycle.\n\n"
                    "**A handler that hands the event off to another thread, queue, or process is not "
                    "covered.** The delivery call returns as soon as the hand-off succeeds, so the message is "
                    "deleted while the actual work is still outstanding, and a Gmail delete cannot be undone.\n\n"
                    "For an asynchronous consumer, leave this option unset and delete from the consumer once "
                    "processing has succeeded — every event carries the `message_id` of its source message, and "
                    "the `delete-message` and `trash-message` actions take that ID",
            },
            "q": <DataProviderOptionInfo>{
                "display_name": "Search criteria",
                "short_desc": "The gmail search criteria for matching messages",
                "desc": "The gmail search criteria for matching messages; ex: `in:inbox to:me@gmail.com "
                    "subject:hello is:unread`",
                "type": (AbstractDataProviderTypeMap."string",),
                "example_value": "in:inbox to:me@gmail.com subject:hello is:unread",
                "required": True,
            },
            "poll_interval": <DataProviderOptionInfo>{
                "display_name": "Poll interval",
                "short_desc": "How often to check for matching emails in seconds",
                "type": (AbstractDataProviderTypeMap."int",),
                "desc": "How often to check for matching emails in seconds; lower bound 30; lower numbers will set "
                    "the minimum polling period",
                "default_value": 120,
            },
            "retrieve_attachments": <DataProviderOptionInfo>{
                "display_name": "Retrieve attachments?",
                "short_desc": "Retrieve attachment data automatically?",
                "type": (AbstractDataProviderTypeMap."bool",),
                "desc": "Retrieve attachment data automatically?",
            },
            "start_date": <DataProviderOptionInfo>{
                "display_name": "Start date",
                "short_desc": "Do not retrieve emails earlier than the given date",
                "type": (AbstractDataProviderTypeMap."date",),
                "desc": "Do not retrieve emails earlier than the given date",
            },
            "snapshot_mode": <DataProviderOptionInfo>{
                "display_name": "Latest message only?",
                "short_desc": "Collapse a backlog to its latest message instead of replaying it?",
                "type": (AbstractDataProviderTypeMap."bool",),
                "desc": "Collapse a backlog to its latest message instead of replaying it.\n\n"
                    "Some feeds are snapshots rather than a log: each message restates the current state, so "
                    "after an outage only the last one is worth processing. With this option set, each polling "
                    "cycle raises one event per group (see `snapshot_key`) carrying the newest matching message, "
                    "and reports the messages it collapsed away in the event's `superseded_count` and "
                    "`superseded_ids` fields. The messages that are collapsed away are never fetched in full, "
                    "so a large backlog costs one message retrieval, not one per message.\n\n"
                    "Leave this unset for a feed where every message must be processed",
            },
            "snapshot_key": <DataProviderOptionInfo>{
                "display_name": "Snapshot grouping",
                "short_desc": "How messages are grouped before the latest one is selected",
                "type": (AbstractDataProviderTypeMap."string",),
                "desc": "How matching messages are grouped before the latest one in each group is selected; "
                    "ignored unless `snapshot_mode` is set.\n\n"
                    "- `all`: one global group, so each cycle raises a single event carrying the newest "
                    "matching message\n"
                    "- `thread`: group by Gmail thread, so each cycle raises one event per thread carrying that "
                    "thread's newest message",
                "default_value": SnapshotKeyAll,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": SnapshotKeyAll,
                        "display_name": "Latest overall",
                        "desc": "Retain the single newest matching message",
                    },
                    <AllowedValueInfo>{
                        "value": SnapshotKeyThread,
                        "display_name": "Latest per thread",
                        "desc": "Retain the newest message in each Gmail thread",
                    },
                ),
            },
            "superseded_action": <DataProviderOptionInfo>{
                "display_name": "Superseded message action",
                "short_desc": "What to do with messages that were collapsed away",
                "type": (AbstractDataProviderTypeMap."string",),
                "desc": "What to do with the messages that `snapshot_mode` collapsed away; ignored unless "
                    "`snapshot_mode` is set.\n\n"
                    "- `ignore`: leave them in the mailbox, so they remain available for audit; they are not "
                    "raised as events again because the watch cursor has moved past them\n"
                    "- `trash`: move them to the Gmail trash, where they can still be recovered\n"
                    "- `delete`: delete them permanently; **this cannot be undone**\n\n"
                    "A removal that fails is logged and the message is left in place; it is not retried, "
                    "because its event has already been raised and the watch cursor has already moved past it",
                "default_value": WSA_IGNORE,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": WSA_IGNORE,
                        "display_name": "Keep",
                        "desc": "Leave superseded messages in the mailbox",
                    },
                    <AllowedValueInfo>{
                        "value": WSA_TRASH,
                        "display_name": "Move to trash",
                        "desc": "Move superseded messages to the Gmail trash",
                    },
                    <AllowedValueInfo>{
                        "value": WSA_DELETE,
                        "display_name": "Delete permanently",
                        "desc": "Delete superseded messages permanently",
                    },
                ),
            },
            "max_messages_per_cycle": <DataProviderOptionInfo>{
                "display_name": "Maximum messages per cycle",
                "short_desc": "The maximum number of messages delivered in one polling cycle",
                "type": (AbstractDataProviderTypeMap."int",),
                "desc": "The maximum number of messages delivered in one polling cycle; unset or `0` means no "
                    "limit.\n\n"
                    "The limit is applied from the **oldest** end of the backlog, so the watch cursor still "
                    "advances contiguously and the remaining messages are delivered by the following cycles "
                    "rather than skipped. Use it to bound the work a single cycle can do when a large backlog "
                    "may accumulate",
            },
        };

        #! Snapshot grouping: retain the newest matching message overall
        const SnapshotKeyAll = "all";

        #! Snapshot grouping: retain the newest message in each Gmail thread
        const SnapshotKeyThread = "thread";

        #! Minimum poll interval in seconds
        const MinPollInterval = 30;

        #! Default poll interval in seconds
        const DefaultPollInterval = 120;

        #! The UTC offsets of the North American zone names of RFC 5322 section 4.3 (obs-zone)
        const ObsoleteZoneOffsets = {
            "EST": "-0500",
            "EDT": "-0400",
            "CST": "-0600",
            "CDT": "-0500",
            "MST": "-0700",
            "MDT": "-0600",
            "PST": "-0800",
            "PDT": "-0700",
        };

        #! For parsing months
        const MonthMap = {
            "jan": 1,
            "feb": 2,
            "mar": 3,
            "apr": 4,
            "may": 5,
            "jun": 6,
            "jul": 7,
            "aug": 8,
            "sep": 9,
            "oct": 10,
            "nov": 11,
            "dec": 12,
        };
    }

    private {
        #! Poll interval in seconds
        int poll_secs;

        #! Retrieve attachments
        bool retrieve_attachments;

        #! Delete emails after retreiving
        bool delete_messages;

        #! Start date for scan
        date start_date;

        #! Match query
        string q;

        #! Current epoch for polling (tracks latest message timestamp); 0 until the first message
        int poll_epoch = 0;

        #! Message IDs already processed at current epoch (deduplication)
        hash<string, bool> last_msg = {};

        #! Listed message IDs known to lie at or before the durable cursor
        /** Gmail's \c after: operator has day granularity, so every cycle re-lists the messages
            already delivered earlier the same day. Retrieving each of them again only to have the
            cursor discard them is pure waste: the cursor is monotonic and a message's
            \c internalDate never changes, so a message the cursor covers once it covers forever.

            The set is rebuilt from each cycle's listing, so it cannot outgrow the query's result
            set, and it is dropped whenever a checkpoint is restored or the connection client is
            replaced, because a restored cursor or replacement account is not necessarily the one
            these IDs were judged against.

            Owned by the polling thread, like the cursor it mirrors: it is written by
            fetchWatchItems() and advanceWatchCursor(), both of which run only there, and cleared by
            restoreCheckpoint() (before polling starts) or at the start of a poll cycle when
            @ref rest_generation has advanced.
        */
        hash<string, bool> covered_msg = {};

        #! Generation of @ref rest for which @ref covered_msg was built (owned by the polling thread)
        int covered_msg_generation = 0;

        #! Cycle-scoped snapshot of @ref rest (owned by the polling thread; released at cycle end)
        *RestClientIo::RestClientIo poll_rest;

        #! How messages are grouped in snapshot mode
        string snapshot_key = SnapshotKeyAll;

        #! Setup info for polling (initialized on first poll)
        hash<auto> setup_info;
    }

    #! Creates the object from a REST connection
    constructor(GoogleRestClient::GoogleRestClientIo rest,
            hash<string, hash<DataProviderOptionInfo>> constructor_options, *hash<auto> options)
            : GoogleDataProviderBase(rest),
              AbstractOrderedWatchDataProvider(GmailMessageWatchDataProviderBase::getPollInterval(
                  DataProviderDataContextHelper::getHash(){keys constructor_options} + options)) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", constructor_options,
            DataProviderDataContextHelper::getHash(){keys constructor_options} + options);
        processOptions(copts);
    }

    #! Stops observing and deletes the object
    destructor() {
        stopEventsIntern();
    }

    #! Process constructor options
    private processOptions(*hash<auto> copts) {
        poll_secs = GmailMessageWatchDataProviderBase::getPollInterval(copts);
        if (copts.retrieve_attachments) {
            retrieve_attachments = True;
        }
        if (copts.delete_messages) {
            delete_messages = True;
        }
        if (copts.start_date) {
            start_date = copts.start_date;
            poll_epoch = mktime(start_date);
        }
        if (copts.snapshot_key.val()) {
            if (copts.snapshot_key != SnapshotKeyAll && copts.snapshot_key != SnapshotKeyThread) {
                throw "CONSTRUCTOR-ERROR", sprintf("snapshot_key %y is unknown; expecting one of %y",
                    copts.snapshot_key, (SnapshotKeyAll, SnapshotKeyThread));
            }
            snapshot_key = copts.snapshot_key;
        }
        setWatchPolicy(copts.snapshot_mode ?? False, copts.superseded_action, copts.max_messages_per_cycle);

        q = copts.q;
    }

    #! Opts in to in-place connection client replacement
    /** @ref covered_msg is cleared on the polling thread at the start of the next cycle after a swap.
    */
    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return NOTHING;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        bool locked = False;
        on_exit if (locked) {
            rest_lock.unlock();
        }
        rest_lock.lock();
        locked = True;
        *RestClientIo::RestClientIo cur_rest = rest;
        *RestClientIo::RestClientIo cur_poll_rest = poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Snapshots @ref rest once for the entire poll cycle and clears @ref covered_msg when the client changed
    private pollOnce(DataProvider::WatchCheckpointCommit commit) {
        hash<auto> snap = snapshotRestClient();
        {
            AutoLock al(rest_lock);
            poll_rest = snap.rest;
        }
        on_exit {
            AutoLock al(rest_lock);
            remove poll_rest;
        }
        if (snap.gen != covered_msg_generation) {
            covered_msg = {};
            covered_msg_generation = snap.gen;
        }
        AbstractOrderedWatchDataProvider::pollOnce(commit);
    }

    #! Returns the REST client for the current cycle, or snapshots the current client outside a cycle
    private RestClientIo::RestClientIo getCycleRest() {
        return poll_rest ?? getRestClient();
    }

    #! Gmail lists messages newest-first, so the watch reverses them before delivery
    string getSourceOrdering() {
        return WSO_DESCENDING;
    }

    #! Returns the effective poll interval in seconds
    private static int getPollInterval(*hash<auto> opts) {
        return max(opts.poll_interval ?? DefaultPollInterval, MinPollInterval);
    }

    #! Setup for a poll operation
    private hash<auto> setup() {
        return {
            "msgtype": GmailMessageWatchDataProvider::getMessageEventType(),
        };
    }

    #! Returns the message type used to validate and convert retrieved messages
    private hash<auto> getSetupInfo() {
        if (!setup_info) {
            setup_info = setup();
        }
        return setup_info;
    }

    #! Returns the configuration that defines which mailbox scan this provider follows
    /** The search criteria select the messages the cursor is a position in, and the start date sets
        where that scan begins, so changing either defines a different scan and must start a new
        cursor.

        Everything else is deliberately excluded: the poll interval, attachment retrieval, message
        deletion, and the snapshot grouping key all change how the same scan is polled or what is done
        with a message once it has been delivered, not which messages the scan covers.  Including them
        would make an ordinary tuning change discard the cursor and redeliver the whole mailbox.
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return {
            "q": q,
            "start_date": start_date,
        };
    }

    #! Restores the Gmail polling cursor
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint.version.typeCode() != NT_INT || checkpoint.version != 1
                || checkpoint.poll_epoch.typeCode() != NT_INT || checkpoint.poll_epoch < 0
                || checkpoint.last_message_ids.typeCode() != NT_LIST) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid Gmail watch checkpoint; expecting version 1, a non-negative "
                "poll_epoch, and last_message_ids";
        }
        hash<string, bool> restored_ids = {};
        foreach string message_id in (checkpoint.last_message_ids) {
            if (!message_id) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid Gmail watch checkpoint; message IDs cannot be empty";
            }
            restored_ids{message_id} = True;
        }
        poll_epoch = checkpoint.poll_epoch;
        last_msg = restored_ids;
        # the covered-message set was judged against the cursor being replaced here
        covered_msg = {};
    }

    #! Durably advances the Gmail polling cursor
    private commitCheckpoint(int message_epoch, string message_id) {
        if (message_epoch < 0 || !message_id) {
            throw "WATCH-CHECKPOINT-ERROR", "cannot persist a Gmail checkpoint with a negative epoch or empty "
                "message ID";
        }
        hash<string, bool> next_ids = message_epoch == poll_epoch ? last_msg : {};
        next_ids{message_id} = True;
        persistCheckpoint({
            "version": 1,
            "poll_epoch": message_epoch,
            "last_message_ids": keys next_ids,
        });
        poll_epoch = message_epoch;
        last_msg = next_ids;
    }

    #! Lists every message matching the watch query, following pagination
    /** @param gmail_query the Gmail search expression
        @param max_pages stop after this many pages; unset means walk every page

        @return the listed message stubs, newest first as Gmail returns them, or an empty list if
        shutdown interrupted the walk

        @note Every page in scope is walked by default. A partial list is not usable: Gmail lists
        newest-first, so stopping early yields the newest messages and delivering any of them would
        advance the watch cursor past older messages that were never listed. If shutdown interrupts
        the walk, this method therefore returns nothing at all and the cycle does no work.
    */
    private list<hash<auto>> listMessages(string gmail_query, *int max_pages) {
        list<hash<auto>> listed = ();
        *string page_token;
        int pages = 0;
        while (True) {
            # 500 is the maximum page size the Gmail API accepts; using it minimizes round trips
            string this_uri = "gmail/v1/users/me/messages?maxResults=500&q=" + encode_url(gmail_query);
            if (page_token.val()) {
                this_uri += "&pageToken=" + encode_url(page_token);
            }
            # the URI holds the query and the page token (qore#9192)
            if (LoggerWrapper::isDebugEnabled()) {
                LoggerWrapper::debug("Gmail polling using URI: %y epoch: %y poll_interval: %ds",
                    http_mask_url(this_uri), poll_epoch, poll_secs);
            }
            hash<auto> res = getCycleRest().restGet(this_uri).body;
            ++pages;
            if (res.messages) {
                listed += res.messages;
            }
            page_token = res.nextPageToken;
            if (!page_token.val()) {
                break;
            }
            if (isStopping()) {
                LoggerWrapper::debug("Gmail: shutting down during pagination after %d page(s); discarding the "
                    "partial list so the cursor cannot advance past unlisted messages", pages);
                return ();
            }
            if (max_pages && pages >= max_pages) {
                break;
            }
        }
        LoggerWrapper::debug("Gmail: listed %d message(s) over %d page(s)", listed.size(), pages);
        return listed;
    }

    #! Retrieves and normalizes one message in full
    private hash<auto> getFullMessage(string message_id) {
        return normalizeMessage(retrieveMessage(message_id));
    }

    #! Retrieves one message in full as Gmail returns it
    private hash<auto> retrieveMessage(string message_id) {
        return getCycleRest().restGet(sprintf("gmail/v1/users/me/messages/%s", message_id)).body;
    }

    #! Converts a message as Gmail returns it to the message of the event
    /** @throw TYPE-VALUE-ERROR the message does not have the structure of the event type
    */
    private hash<auto> normalizeMessage(hash<auto> msg) {
        # try to decode body as base64 if there is a Content-Transfer-Encoding header
        # do not allow message bodies to be re-encoded as base64
        processHeaders(\msg.payload, GmailMessageEventDataType::Fields,
            GmailMessageEventDataType::PartFields);

        # check message structure and convert types where necessary
        msg = getSetupInfo().msgtype.acceptsValue(msg);

        # convert base64-decoded message bodies to strings if they have text MIME types
        processBody(\msg.payload);
        return msg;
    }

    #! Returns the message's position in the feed in seconds since the epoch
    private static int getMessageEpoch(auto internal_date) {
        return int(internal_date) / 1000;
    }

    #! Returns @ref True if the cycle needs a cheap ordering pass before fetching payloads
    /** Collapsing a backlog or bounding a batch means deciding which messages to deliver before
        paying for their payloads, which needs each message's timestamp up front. Without either
        option every listed message is delivered anyway, so the full retrieval doubles as the
        ordering pass and no extra API call is made.

        @note The cursor discarding re-listed messages is deliberately not a reason to turn the
        ordering pass on. A \c messages.get costs the same Gmail quota whatever format it requests,
        so an ordering pass for cursor filtering would charge every delivered message a second
        retrieval forever in order to make the repeated ones cheaper. The repeated ones are instead
        removed outright by @ref covered_msg, which retrieves a message the cursor covers at most
        once.
    */
    private bool usesOrderingPass() {
        return hasSnapshotMode() || getMaxItemsPerCycle() > 0;
    }

    #! Returns the cycle's candidate messages
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        string gmail_query = q;
        if (poll_epoch) {
            # Include the preceding second so messages sharing the checkpoint second can be
            # deduplicated by ID instead of being lost if Gmail applies a strict timestamp bound.
            gmail_query += sprintf(" after:%d", poll_epoch - 1);
        }
        bool ordering_pass = usesOrderingPass();
        list<hash<WatchItemInfo>> items = ();
        # rebuilt from this cycle's listing so that IDs the query no longer returns are forgotten
        hash<string, bool> next_covered = {};
        int covered = 0;
        foreach hash<auto> minfo in (listMessages(gmail_query)) {
            # check for shutdown between REST calls
            if (isStopping()) {
                return ();
            }
            if (covered_msg{minfo.id}) {
                # the cursor already covers this message and cannot uncover it, so there is nothing
                # to learn from retrieving it again
                next_covered{minfo.id} = True;
                ++covered;
                continue;
            }
            hash<auto> msg;
            if (ordering_pass) {
                # "minimal" returns the message's identity, thread, and internalDate without its
                # payload, so a message that is about to be collapsed away costs almost nothing
                msg = getCycleRest().restGet(sprintf("gmail/v1/users/me/messages/%s?format=minimal", minfo.id)).body;
            } else {
                # normalized when the message is dispatched: one that is refused is then a dispatch failure, which is
                # reported as the item that blocks the feed and does not hold the messages before it (qore#10402)
                msg = retrieveMessage(minfo.id);
            }
            hash<WatchItemInfo> item = <WatchItemInfo>{
                "id": msg.id,
                "order_key": GmailMessageWatchDataProviderBase::getMessageEpoch(msg.internalDate),
                "group_key": snapshot_key == SnapshotKeyThread ? msg.threadId : NOTHING,
                "data": ordering_pass ? NOTHING : msg,
            };
            if (!isNewWatchItem(item)) {
                next_covered{item.id} = True;
            }
            push items, item;
        }
        if (covered) {
            LoggerWrapper::debug("Gmail: %d listed message(s) known to be covered by the cursor (epoch %d); no "
                "retrieval performed for them", covered, poll_epoch);
        }
        # messages delivered later in this cycle are added by advanceWatchCursor()
        covered_msg = next_covered;
        return items;
    }

    #! Returns @ref True if the message lies beyond the durable cursor
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        int msg_epoch = item.order_key;
        if (msg_epoch > poll_epoch) {
            return True;
        }
        if (msg_epoch == poll_epoch) {
            return !last_msg{item.id};
        }
        return False;
    }

    #! Retrieves the message payload, including attachment data when requested
    private auto fetchWatchItemPayload(hash<WatchItemInfo> item) {
        hash<auto> msg = normalizeMessage(item.data ?? retrieveMessage(item.id));
        if (retrieve_attachments) {
            msg = addAttachments(msg);
            LoggerWrapper::info("Gmail: matched message %y attachments: %d", msg.id, msg.attachments.size());
        } else {
            LoggerWrapper::info("Gmail: matched message %y", msg.id);
        }
        return msg;
    }

    #! Retrieves and attaches the message's attachment data
    private hash<auto> addAttachments(hash<auto> msg) {
        msg.attachments = ();
        addPartAttachments(\msg, msg.payload.parts);
        return msg;
    }

    #! Retrieves and attaches the attachment data of the given parts and of the parts of multipart parts
    /** The attachments of an attached message (\c message/rfc822) belong to that message and are not added
    */
    private addPartAttachments(reference<hash<auto>> msg, *list<auto> parts) {
        foreach hash<auto> part in (parts) {
            if (*string aid = part.body.attachmentId) {
                # retrieve attachment; skip on error to preserve the message event
                string atturi = sprintf("gmail/v1/users/me/messages/%s/attachments/%s", msg.id, aid);
                try {
                    hash<auto> att = getCycleRest().restGet(atturi).body;
                    msg.attachments += getAttachment(att, part.headers);
                } catch (hash<ExceptionInfo> att_ex) {
                    LoggerWrapper::warn("Gmail: failed to retrieve attachment %y for message %y: %s",
                        aid, msg.id, http_get_masked_exception_string(att_ex));
                }
            }
            if (part.mimeType =~ /^multipart\//i) {
                addPartAttachments(\msg, part.parts);
            }
        }
    }

    #! Raises the event for one message
    private dispatchWatchItem(hash<WatchItemInfo> item, auto payload, list<hash<WatchItemInfo>> superseded) {
        hash<auto> msg = payload;
        if (superseded) {
            msg += {
                "superseded_count": superseded.size(),
                "superseded_ids": map $1.id, superseded,
            };
        }
        messageReceived(msg);
    }

    #! Durably advances the Gmail cursor to the given message
    private advanceWatchCursor(hash<WatchItemInfo> item) {
        int msg_epoch = item.order_key;
        bool epoch_updated = msg_epoch > poll_epoch;
        commitCheckpoint(msg_epoch, item.id);
        # the cursor now covers this message; the next cycle re-lists it and must not pay to
        # retrieve it again just to discard it
        covered_msg{item.id} = True;
        if (epoch_updated) {
            LoggerWrapper::debug("Gmail using new epoch: %y", poll_epoch);
        }
    }

    #! Deletes the source message when the watch was configured to do so
    /** @note the message is deleted because its event was raised, which is not the same as the
        consumer having processed it; see @ref watch_removal_semantics
    */
    private afterWatchItemDispatched(hash<WatchItemInfo> item, auto payload) {
        if (delete_messages) {
            getCycleRest().restDel(sprintf("gmail/v1/users/me/messages/%s", item.id));
            LoggerWrapper::info("Gmail: deleted matched message %y", item.id);
        }
    }

    #! Trashes or deletes the messages that snapshot mode collapsed away
    /** A failure is logged per message and does not stop the others: the retained event has already
        been raised and its cursor committed, so nothing can be lost by continuing, and the message
        left behind is simply not raised again.
    */
    private applySupersededAction(list<hash<WatchItemInfo>> superseded) {
        string action = getSupersededAction();
        if (action == WSA_IGNORE) {
            return;
        }
        foreach hash<WatchItemInfo> item in (superseded) {
            try {
                if (action == WSA_TRASH) {
                    getCycleRest().restPost(sprintf("gmail/v1/users/me/messages/%s/trash", item.id), {});
                } else {
                    getCycleRest().restDel(sprintf("gmail/v1/users/me/messages/%s", item.id));
                }
                LoggerWrapper::info("Gmail: applied superseded action %y to message %y", action, item.id);
            } catch (hash<ExceptionInfo> ex) {
                LoggerWrapper::warn("Gmail: could not apply superseded action %y to message %y: %s; the message "
                    "is left in place and will not be raised again", action, item.id,
                    http_get_masked_exception_string(ex));
            }
        }
    }

    #! Returns one matching message for use as example event data, without delivering it
    private *hash<auto> getExampleMessage() {
        try {
            # one page is enough for an example
            foreach hash<auto> minfo in (listMessages(q, 1)) {
                hash<auto> msg = getFullMessage(minfo.id);
                return retrieve_attachments ? addAttachments(msg) : msg;
            }
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::error("Gmail error retrieving example message: %s", http_get_masked_exception_string(ex));
        }
    }

    #! Logs an error raised during a polling cycle
    private logPollError(hash<ExceptionInfo> ex) {
        LoggerWrapper::error("Gmail error retrieving emails: %s; polling again in %ds",
            http_get_masked_exception_string(ex), poll_secs);
    }

    #! Logs an informational message about a polling cycle
    private logWatchInfo(string fmt, ...) {
        LoggerWrapper::logArgs(LoggerLevel::INFO, "Gmail: " + fmt, argv);
    }

    #! Logs a debug-level message about a polling cycle
    private logWatchDebug(string fmt, ...) {
        LoggerWrapper::logArgs(LoggerLevel::DEBUG, "Gmail: " + fmt, argv);
    }

    #! Returns the current Gmail cursor position for log messages
    private *string getWatchCursorDescription() {
        return sprintf("cursor epoch %d = %y", poll_epoch, poll_epoch ? localtime(poll_epoch) : NOTHING);
    }

    #! Process headers and body
    private processHeaders(*reference<hash<auto>> msg, hash<auto> fields, *hash<auto> pfields) {
        # reformat message to make it more user-friendly
        msg.headers = map {
            $1.name: getHeaderValue($1.value, fields{$1.name}),
        }, msg.headers, $1.value.val();

        for (int i = 0; i < msg.parts.size(); ++i) {
            processHeaders(\msg.parts[i], pfields ?? fields);
        }
    }

    #! Process body
    private processBody(*reference<hash<auto>> msg) {
        # headers / body
        if (msg.headers."Content-Type".val() && msg.body.size) {
            bool text = is_mime_text(msg.headers."Content-Type");
            if (text && (msg.body."data".typeCode() == NT_BINARY)) {
                msg.body."data" = msg.body."data".toString();
            }
        }

        for (int i = 0; i < msg.parts.size(); ++i) {
            processBody(\msg.parts[i]);
        }
    }

    #! Returns the ISO 8601 zone designator of the zone of an RFC 5322 date
    /** A UTC offset is the offset; a zone name is as RFC 5322 section 4.3 (obs-zone) defines it: the North American
        zone names have their offsets ("EST" is -0500), and any other name is -0000, which is UTC
    */
    private static string getZoneDesignator(string zone) {
        if (zone =~ /^[-+][0-9]{4}$/) {
            return zone;
        }
        return ObsoleteZoneOffsets{zone.upr()} ?? "Z";
    }

    #! Get header value
    private static auto getHeaderValue(string val, hash<auto> f) {
        if (f.type == AbstractDataProviderTypeMap."*date" || f.type == AbstractDataProviderTypeMap."date") {
            # a value that is not valid in its encoding (message data) cannot be parsed (qore#6553)
            if (!val.isEncodingValid()) {
                return;
            }
            val =~ s/^[^,]+,\s*//;
            val =~ s/ +/ /g;
            list<string> l = val.split(" ");
            # Expect at least: day mon year time tz (5 tokens)
            if (l.size() < 5) {
                return;
            }
            if (*int m = MonthMap{l[1].lwr()}) {
                return date(sprintf("%04d-%02d-%02dT%s%s", l[2], m, l[0], l[3], getZoneDesignator(l[4])));
            }
            return;
        }
        if (f.type instanceof ListDataType) {
            return val.split(",", "\'", True);
        }
        return val;
    }

    #! Get header value
    private static auto getHeaderValue(string val) {
        return val;
    }

    #! Returns attachment data
    private hash<auto> getAttachment(hash<auto> att, *hash<auto> hdr) {
        string filename;
        # try to get filename
        if (hdr."Content-Disposition" && (*string fn =
            (hdr."Content-Disposition" =~ x/filename="([^"]+)"/)[0])) {
            filename = fn;
        }
        # try to determine the content type
        *string content_type = hdr."Content-Type";
        # a header that is not valid in its encoding (message data) cannot be processed: it is taken as missing
        # (qore#6553)
        if (content_type.val() && !content_type.isEncodingValid()) {
            remove content_type;
        }
        *string encoding;
        if (content_type.val()) {
            # the charset is untrusted data, which selects only an encoding that Qore knows or a standard character
            # set; any other charset is ignored (issue #6460)
            encoding = get_known_encoding((content_type =~ x/charset="([^"]+)"/)[0]);
            content_type =~ s/;.*//;
        } else if (filename.val()) {
            content_type = get_mime_type_from_ext(filename);
        }
        # get filename from content type, if necessary
        if (!filename.val() && content_type.val() && (*string fn = (content_type =~ x/name=([^;]+)/)[0]).val()) {
            filename = fn;
        }
        # Watch attachments bypass the action response type. Apply the same check before decoding text.
        binary bytes;
        try {
            bytes = GoogleDataProvider::Base64UrlBinaryOutputType.acceptsValue(att."data");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "TYPE-VALUE-ERROR") {
                rethrow ex.err, sprintf("attachment member 'data': %s", ex.desc);
            }
            rethrow;
        }
        data body = content_type.val() && is_mime_text(content_type) ? bytes.toString(encoding) : bytes;
        hash<auto> attachment = {
            "hdr": hdr,
            "body": body,
        };
        if (filename.val()) {
            attachment.filename = filename;
        }
        if (content_type) {
            attachment.content_type = content_type;
        }
        if (encoding) {
            attachment.encoding = encoding;
        }
        return attachment;
    }

    #! Raise events
    abstract private messageReceived(hash<auto> msg);
}
}
