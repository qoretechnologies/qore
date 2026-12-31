# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractWatchDataProviderBase.qc abstract base class for polling Watch data providers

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

#! Feature constant indicating that watch providers support account-marked checkpoints and restart notifications
/** Hosts can test for this constant rather than checking the module version.

    @since %DataProvider 3.76
*/
public const bool DP_HAS_WATCH_ACCOUNT_CHECKPOINT = True;

#! Reason why a watch data provider restarted from a fresh position
/** @since %DataProvider 3.76
*/
public enum WatchRestartReason : string {
    #! The connection's account changed relative to the stored checkpoint
    WRR_ACCOUNT = "account",

    #! The service refused the stored position as expired or no longer valid
    WRR_REFUSED = "refused",
}

#! Details passed to @ref AbstractWatchDataProviderBase::setWatchRestartedHandler()
/** @since %DataProvider 3.76
*/
public hashdecl WatchRestartInfo {
    #! Why the watch restarted from a fresh position: one of @ref WatchRestartReason
    string reason;

    #! Timestamp of the previous stored position, if known
    *date previous_position_time;

    #! Timestamp from which the watch is reporting again
    date restart_time;
}

#! The capability with which a watch data provider stores its checkpoint in one step of its own watch cycle
/** The base class passes a new object of this class only to the provider's own step that may advance its cursor:
    @ref DataProvider::AbstractWatchDataProviderBase::pollOnce() "pollOnce(WatchCheckpointCommit)"
    of a provider that implements its polling itself, and
    @ref DataProvider::AbstractOrderedWatchDataProvider::advanceWatchCursor() "advanceWatchCursor(hash<WatchItemInfo>, WatchCheckpointCommit)" for each item that an
    @ref DataProvider::AbstractOrderedWatchDataProvider "AbstractOrderedWatchDataProvider" dispatched.  @ref commit()
    stores the provider's checkpoint through the saver that the host configured for it
    (@ref DataProvider::AbstractWatchDataProviderBase::setCheckpointPersistence() "setCheckpointPersistence()"), so a
    provider whose class sandboxed code declares, which cannot call the private
    @ref DataProvider::AbstractWatchDataProviderBase::persistCheckpoint() "persistCheckpoint()", keeps a durable cursor.

    Code that is not given the object cannot store the checkpoint: the provider's logger, its observers and any other
    holder of the provider are not given it.  A provider that keeps the object where other code can reach it (a public
    member, or a public method that uses it) gives it to that code, also to observers and loggers that run on the
    polling thread during the step.  The object is valid only on the provider's polling thread during the step
    that it was passed to, and only for that provider; an object kept or created otherwise is refused (see
    @ref DataProvider::AbstractWatchDataProviderBase::commitWatchCheckpoint() "commitWatchCheckpoint()").

    @since DataProvider 3.13
*/
public class WatchCheckpointCommit {
    private:internal {
        #! the provider whose checkpoint the object commits
        AbstractWatchDataProviderBase provider;
    }

    #! Creates the object for the given provider; only an object that the provider's base class passed to its step is
    #! valid
    constructor(AbstractWatchDataProviderBase provider) {
        self.provider = provider;
    }

    #! Durably stores the provider's checkpoint
    /** @param checkpoint the provider-owned checkpoint, which the provider's restoreCheckpoint() receives after a
        restart; plain data (no object, closure or call reference) of at most
        @ref DataProvider::AbstractWatchDataProviderBase::WatchCheckpointMaxSize "WatchCheckpointMaxSize" bytes
        serialized

        @throw WATCH-CHECKPOINT-ERROR the object is not valid (see
        @ref DataProvider::AbstractWatchDataProviderBase::commitWatchCheckpoint() "commitWatchCheckpoint()"), the
        checkpoint of the item was already committed, polling is being stopped, the checkpoint is not plain data, or
        it is too large
        @throw any exception of the host's saver: the checkpoint was not stored
    */
    commit(hash<auto> checkpoint) {
        provider.commitWatchCheckpoint(self, checkpoint);
    }
}

#! Abstract base class for polling Watch data providers
/**
    Provides common thread lifecycle management for Watch data providers that poll an external
    API at regular intervals. Subclasses implement @ref pollOnce() (or @ref DataProvider::AbstractWatchDataProviderBase::pollOnce() "pollOnce(WatchCheckpointCommit)") to perform the actual data
    fetching and observer notification.

    Features:
    - WaitGroup-based thread lifecycle management
    - Condition-based sleep for instant wakeup on stop (no busy-wait polling)
    - Clean shutdown with @ref stopEventsIntern()

    @par Dispatch order
    A provider whose events represent an <b>ordered feed</b> must dispatch them in ascending source
    order, and must declare that it does so with @ref getSourceOrdering() and
    @ref hasAscendingDispatch(). Order is not a presentation detail: a watch cursor is monotonic, so
    dispatching a newer item before an older one advances the cursor past an item that has not been
    delivered, and a failure at that point drops the older item permanently. A provider whose feed
    has no comparable order declares @ref WSO_UNORDERED; a provider whose upstream ordering has not
    been established declares @ref WSO_UNKNOWN and therefore offers no ordering guarantee at all.

    @ref DataProvider::AbstractOrderedWatchDataProvider "AbstractOrderedWatchDataProvider" implements
    the whole ordered sequence — fetch, sort, cursor filtering, optional collapse, in-order dispatch,
    and advance-on-success — so a provider should only implement @ref pollOnce() directly when its
    feed does not fit that shape.

    @par Durability
    Checkpoint persistence is optional at this layer because %Qore does not own a database:
    - <b>with</b> a persistence callback configured through @ref setCheckpointPersistence(): the
      cursor is durable, so delivery is at-least-once across host reloads and restarts;
    - <b>without</b> one: the cursor lives only in memory and behavior after a restart is
      provider-specific — typically the provider resumes from its configured start position, or from
      the restart time when it has none.

    @anchor watch_checkpoint_commit
    @par Checkpoints of providers that sandboxed code declares
    A class that sandboxed code declares cannot call the private @ref persistCheckpoint() of this trusted class, so
    such a provider stores its checkpoint with the @ref DataProvider::WatchCheckpointCommit "WatchCheckpointCommit"
    object that the base class passes only to its own step: it implements @ref DataProvider::AbstractWatchDataProviderBase::pollOnce() "pollOnce(WatchCheckpointCommit)" (or, for an
    ordered provider, @ref DataProvider::AbstractOrderedWatchDataProvider::advanceWatchCursor() "advanceWatchCursor(hash<WatchItemInfo>, WatchCheckpointCommit)") and calls
    @ref DataProvider::WatchCheckpointCommit::commit() "WatchCheckpointCommit::commit()".  Code that the provider does
    not give the object to (its logger, its observers, any other holder of the provider) cannot store its checkpoint,
    and a copy of a provider does not keep the original's saver (see copy()).

    @anchor watch_removal_semantics
    @par Removal follows the delivery call, not the consumer's work
    A watch provider observes one thing: that raising an event returned without an exception.
    @ref DataProvider::Observable::notifyObservers() "notifyObservers()" lets observer failures
    reach the source, so that single fact does cover a consumer that does its work <b>in the
    delivery thread</b>: such a consumer signals failure by throwing, the cycle stops without
    advancing the cursor, no post-dispatch action runs, and the item is delivered again.

    It does not, and at this layer cannot, cover a consumer that hands the event off to another
    thread, queue, or process. There the delivery call returns as soon as the hand-off succeeds, so
    an option that removes the source item after its event has been raised (ex: deleting mail)
    removes it while the real work is still outstanding, and a consumer that then fails, times out,
    or is restarted mid-processing has lost the source item. Providers must document such options in
    exactly those terms and must not describe them as covering an asynchronous consumer. Workloads
    with an asynchronous consumer leave those options unset and act from the consumer once
    processing has succeeded, using the item identity that every event carries.

    @since DataProvider 3.4
*/
public class AbstractWatchDataProviderBase inherits DataProvider::DelayedObservable {
    public {
        #! The maximum size of a checkpoint that a @ref DataProvider::WatchCheckpointCommit "WatchCheckpointCommit"
        #! stores, in bytes of its serialized form
        /** @since DataProvider 3.13
        */
        const WatchCheckpointMaxSize = 64 * 1024;
    }

    private:internal {
        #! The TID of the polling thread while it is running; protected by @ref sleep_m
        /** internal: stopping the provider cancels this thread, so a subclass must not be able to set it
        */
        *int poll_tid;

        #! The cancellation scope of the polling loop while the polling thread runs; protected by @ref sleep_m
        /** internal: stopping the provider requests it, so a subclass must not be able to set it
        */
        *CancellationScope poll_scope;

        #! The valid checkpoint commit object, if any (qore#7032)
        /** internal: only the base classes set it, on the polling thread, for the step that they pass it to; read and
            written only by the polling thread
        */
        *WatchCheckpointCommit current_commit;

        #! The REST client of the current look, which knows the time of the service; see @ref getServiceClockOffset()
        /** internal: it is taken when the look first asks for the time and released when the look ends, as the client
            of the provider can be replaced while it polls
        */
        *object service_client;

        #! True if the valid commit object is for one item, which commits once
        bool commit_per_item = False;

        #! True if the checkpoint of the current item was committed
        bool commit_done = False;

        #! True if the subclass commits per item (AbstractOrderedWatchDataProvider), not per poll
        bool item_commits = False;

        #! SHA-256 digest read from a restored checkpoint, if any (never logged)
        *string restored_account_digest;

        #! Timestamp of the last stored position, if known
        *date restored_position_time;

        #! Copy of a restored checkpoint waiting to be upgraded with an account digest
        *hash<auto> restored_checkpoint;

        #! SHA-256 digest of the current connection's account identity (never logged)
        *string current_account_digest;

        #! True once the account identity has been verified before the first poll
        bool account_verified = False;

        #! True after resetting a refused position until a poll succeeds with the fresh position
        bool refused_reset_pending = False;

        #! Optional callback notified when the watch restarts from a fresh position
        *code<nothing(hash<WatchRestartInfo>)> restarted_handler;
    }

    private {
        #! WaitGroup for tracking the polling thread
        WaitGroup wg();

        #! Mutex for condition-based sleep
        Mutex sleep_m();

        #! Condition for instant wakeup on stop
        Condition sleep_cond();

        #! Stop flag
        bool stop_flag = False;

        #! True once the polling thread has been started
        bool started = False;


        #! Optional callback that durably stores a provider-owned checkpoint
        *code<nothing(hash<auto>)> checkpoint_saver;

        #! Poll interval in seconds
        int poll_interval_secs;
    }

    #! Creates the object
    /** @param poll_interval_secs the polling interval in seconds
    */
    constructor(int poll_interval_secs) {
        self.poll_interval_secs = poll_interval_secs;
    }

    #! Creates the object with the polling interval of its options
    /** The interval is the \c poll_interval option.  If the options have none, it is taken from the values of the
        action that the provider is made for (see @ref DataProviderDataContextHelper), so a trigger polls as its form
        says.

        @param options the options that the provider was created with
        @param default_interval_secs the polling interval in seconds if neither the options nor the action have one
        @param min_interval_secs the shortest polling interval in seconds; a shorter one is raised to it

        @note a text that is no number is not an interval, so the default interval is used

        @par Example
        @code{.py}
constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
        : AbstractWatchDataProviderBase(options, DefaultPollInterval, MinPollInterval) {
}
        @endcode

        @since DataProvider 3.70
    */
    constructor(*hash<auto> options, int default_interval_secs, int min_interval_secs) {
        poll_interval_secs = max(AbstractWatchDataProviderBase::getInterval(options.poll_interval)
            ?? AbstractWatchDataProviderBase::getInterval(DataProviderDataContextHelper::getHash().poll_interval)
            ?? default_interval_secs, min_interval_secs);
    }

    #! Returns the seconds of a polling interval, or @ref NOTHING if the value is empty or no number
    private:internal static *int getInterval(auto value) {
        switch (value.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_DATE:
                return value.toInt();
            case NT_STRING:
                return value =~ /^\s*[-+]?[0-9]/ ? trim(value).toInt() : NOTHING;
        }
    }

    #! Returns the date/time value of a start date
    /** A text is converted strictly.  A soft conversion makes 1970 of a text that is no date, and the trigger would
        deliver everything that the service has.

        @param value the start date; @ref NOTHING, @ref NULL, and an empty string mean that there is none

        @throw WATCH-CHECKPOINT-ERROR the value is no absolute date/time value and no text with one

        @since DataProvider 3.70
    */
    private static *date getStartDate(auto value) {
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
                # ex: INVALID-DATE
            }
        }
        if (!exists rv || !rv.absolute()) {
            # the value is not in the text, as another option's value could have been given by mistake
            throw "WATCH-CHECKPOINT-ERROR", sprintf("the watch start date must be an absolute date/time value or a "
                "text with one; got %s", value.typeCode() == NT_DATE ? "a relative date/time value"
                    : value.typeCode() == NT_STRING ? "a text that is no such date/time value"
                    : sprintf("type %y", value.type()));
        }
        return rv;
    }

    #! Returns @ref True if the start date is a value of the action that the provider is made for
    /** Such a date belongs in the checkpoint and not in the stream identity (@ref getWatchStreamIdentityImpl()): with
        it, a trigger would not find the checkpoint any more that it stored before it used the date, and a date that is
        computed at each start would never find one.  An action has its start date under the name \c start_date or
        \c since.

        @param start_date the start date that the provider was created with

        @see keepsPosition()

        @since DataProvider 3.70
    */
    private static bool isActionStartDate(*date start_date) {
        if (!exists start_date) {
            return False;
        }
        *hash<auto> values = DataProviderDataContextHelper::getHash();
        foreach auto value in ((values.start_date, values.since)) {
            try {
                *date action_date = AbstractWatchDataProviderBase::getStartDate(value);
                if (exists action_date && action_date == start_date) {
                    return True;
                }
            } catch (hash<ExceptionInfo> ex) {
                # ex: WATCH-CHECKPOINT-ERROR; the action has another value with this name
            }
        }
        return False;
    }

    #! Returns @ref True if a provider goes on at its stored position, whatever start date its action has now
    /** A start date that is the same or a later one than the stored one does not count: it can be computed at each
        start, such as "a week ago", and the records since the last delivery must not be lost.  An earlier one, or the
        first one, takes the provider back to that date.  A date after the position never skips records.  A provider
        that still waits for the stored date has not gone on from there: another date takes its place, also a later one,
        and without a date the provider starts from now.

        @param start_date the start date of the action
        @param position the stored position
        @param stored_start_date the start date that was stored with the position

        @since DataProvider 3.70
    */
    private static bool keepsPosition(*date start_date, date position, auto stored_start_date) {
        if (position == stored_start_date && position > now_us() && start_date != stored_start_date) {
            return False;
        }
        return !exists start_date || start_date >= position
            || (stored_start_date.typeCode() == NT_DATE && start_date >= stored_start_date);
    }

    #! Returns how far the clock of the service is from the local one
    /** The local clock can be ahead.  A position in the feed that is taken from it is then later than the time of the
        service, and what happens there in between would never be reported.

        The number comes from the REST client of the provider (see
        @ref DataProvider::AbstractDataProvider::getRestClientForGenericCall()
        "AbstractDataProvider::getRestClientForGenericCall()"), which takes it from the answers of the service, so
        call this method after a request.

        A look uses the client that the provider has when this method is first called in it: a client that replaces it
        while the look runs has no answer yet.  A provider whose look asks for the time only after its request calls
        this method before the request, too.  A provider that keeps the client of the look itself has it in a member
        named \c active_poll_rest while the look runs (see
        @ref DataProvider::AbstractDataProvider::ActivePollRestMemberName "ActivePollRestMemberName"): this client is
        always asked first.

        @return a relative date/time value to add to a local time, negative if the local clock is ahead; 0 if the
        provider has no REST client, or if no answer has given the time of the service yet

        @see getServiceTime()

        @since DataProvider 3.77
    */
    private date getServiceClockOffset() {
        if (self instanceof AbstractDataProvider) {
            # the client that the requests of the look use, also if the time was asked for before the look took it
            service_client = getActivePollClient()
                ?? service_client
                ?? cast<AbstractDataProvider>(self).getRestClientForGenericCall();
        }
        *object client = service_client;
        return client && client.hasCallableMethod("getServiceClockOffset")
            ? client.getServiceClockOffset()
            : 0s;
    }

    #! Returns the client that the provider keeps for the current look, if any
    private:internal *object getActivePollClient() {
        if (!SandboxManager::isObjectOwnedByCaller(self)) {
            return;
        }
        try {
            *AbstractClassMember m = Class::getClass(self).getMember(AbstractDataProvider::ActivePollRestMemberName);
            if (m) {
                auto val = m.getValue(self);
                # a member that is used for something else does not take the place of the client
                return val.typeCode() == NT_OBJECT && val.hasCallableMethod("getServiceClockOffset") ? val : NOTHING;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                rethrow;
            }
            # as for the member "rest": without reflection there is no such client
        }
        return NOTHING;
    }

    #! Returns the current time of the service, as far as it is known, otherwise the local time
    /** @see getServiceClockOffset()

        @since DataProvider 3.77
    */
    private date getServiceTime() {
        return now_us() + getServiceClockOffset();
    }

    #! Returns the polling interval in seconds
    int getPollIntervalSeconds() {
        return poll_interval_secs;
    }

    #! Configures durable checkpoint persistence for the watch provider
    /** The checkpoint is restored synchronously before this method returns. Watch providers call the
        callback only after raising an event successfully, so they can offer at-least-once event
        delivery across process restarts.

        This method must be called before @ref observersReady(). A checkpoint is deliberately opaque
        to this base class; subclasses validate and restore their own checkpoint format.

        @param checkpoint the previously stored checkpoint, if any
        @param saver a callback that durably stores a replacement checkpoint before returning

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider: the
        saver runs in the provider's polling thread, for all of its users; a provider that a factory makes for
        sandboxed code is created by library code
        @throw WATCH-CHECKPOINT-ERROR if polling has already started
        @throw any exception raised while validating the provider-owned checkpoint or storing a
        replacement checkpoint

        @par Example
        A mail integration can restore its last delivered server message ID before observers start,
        then store each new ID transactionally after the message event has been accepted.

        @note The saver belongs to this provider instance: a host stores the checkpoints of a provider whose class
        sandboxed code declares under a key of its own registration of the provider (the tenant and the provider's
        configured name, for example), never under @ref getWatchStreamIdentity() alone, which that code implements
        and could make equal to the identity of another provider's stream.

        @see getWatchStreamIdentity()
        @see @ref watch_checkpoint_commit

        @since DataProvider 3.6
    */
    setCheckpointPersistence(*hash<auto> checkpoint, code<nothing(hash<auto>)> saver) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the checkpoint persistence of");
        AutoLock al(sleep_m);
        if (started) {
            throw "WATCH-CHECKPOINT-ERROR", "checkpoint persistence cannot be configured after polling has started";
        }
        if (checkpoint) {
            restoreCheckpoint(checkpoint);
            if (checkpoint.account_digest.typeCode() == NT_STRING && checkpoint.account_digest.val()) {
                restored_account_digest = checkpoint.account_digest;
            } else {
                remove restored_account_digest;
            }
            if (checkpoint.position_time.typeCode() == NT_DATE && checkpoint.position_time.absolute()) {
                restored_position_time = checkpoint.position_time;
            } else {
                remove restored_position_time;
            }
            restored_checkpoint = checkpoint;
        } else {
            remove restored_account_digest;
            remove restored_position_time;
            remove restored_checkpoint;
        }
        checkpoint_saver = saver;
    }

    #! Sets the handler called when the watch restarts from a fresh position
    /** Invoked once per restart (outside of the provider's locks) when either:
        - the connection's account changed relative to the stored checkpoint (@ref WRR_ACCOUNT), or
        - the service refused the stored position as expired or no longer valid (@ref WRR_REFUSED).

        An exception thrown by \a handler is logged via @ref logPollError() and changes nothing.

        @param handler callback receiving @ref WatchRestartInfo

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw WATCH-HANDLER-ERROR polling has already started

        @since %DataProvider 3.76
    */
    setWatchRestartedHandler(code<nothing(hash<WatchRestartInfo>)> handler) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the watch restart handler of");
        AutoLock al(sleep_m);
        if (started) {
            throw "WATCH-HANDLER-ERROR", "the watch restart handler cannot be configured after polling has started";
        }
        restarted_handler = handler;
    }

    #! Called when all observers have been added to the object
    /** Starts the background polling thread. Safe to call multiple times; only the first call
        starts a thread.
    */
    observersReady() {
        AutoLock al(sleep_m);
        if (stop_flag || started) {
            return;
        }
        started = True;
        wg.add();
        on_error {
            started = False;
            wg.done();
        }
        # the thread gives up the provider before it reports its end (issue #10454)
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractWatchDataProviderBase prov = self;
        job.push(sub () { prov.pollThread(); });
        background BackgroundCall::run(job, wg);
    }

    #! Called to stop generating events
    stopEvents() {
        stopEventsIntern();
    }

    #! Returns @ref True if the polling thread is running
    bool isActive() {
        AutoLock al(sleep_m);
        return started && !stop_flag;
    }

    #! Stops event generation and waits for the polling thread to exit
    /** A provider whose polling never started is only marked stopped: it has no polling operation to cancel and no
        thread to wait for (also a copy, which does not share the original's polling, see copy()).  A thread that could
        not start to poll is waited for, as it still holds the provider while it logs the error.

        The polling thread itself does not wait: an observer can stop the events in it, and the thread can hold the last
        reference to the provider, whose destructor stops the events in it then; it ends once this has returned.
    */
    private stopEventsIntern() {
        bool polling;
        {
            AutoLock al(sleep_m);
            stop_flag = True;
            sleep_cond.broadcast();
            polling = started;
        }
        if (polling) {
            # Cancel any in-flight polling operation (e.g., a blocked HTTP request)
            try {
                cancelPollOperation();
            } catch (hash<ExceptionInfo> ex) {
                # Ignore cancel errors to ensure wg.wait() always runs
            }
            cancelPollThread();
        }
        BackgroundCall::wait(wg);
    }

    #! Cancels the polling thread, so that a blocking operation in it, such as an HTTP request, ends at once
    /** The polling loop runs in a @ref Qore::Thread::CancellationScope "CancellationScope", which is requested here;
        observer notifications and checkpoint persistence are not interrupted, as they run with cancellation deferred.
        The scope's release withdraws only this request: a cancellation of the polling thread by any other requester
        stays pending.
    */
    private cancelPollThread() {
        AutoLock al(sleep_m);
        if (poll_scope && poll_tid != gettid()) {
            poll_scope.cancel("event polling stopped");
        }
    }

    #! Polling thread main loop
    private pollThread() {
        *CancellationScope scope;
        try {
            scope = new CancellationScope(NOTHING, "event polling stopped");
        } catch (hash<ExceptionInfo> ex) {
            # polling cannot start: the error is reported, and the provider is no longer active (also in a cancelled
            # thread, which gets no lock)
            defer_thread_cancel(sub () {
                AutoLock al(sleep_m);
                started = False;
            });
            logPollError(ex);
            return;
        }
        {
            AutoLock al(sleep_m);
            poll_tid = gettid();
            poll_scope = scope;
        }
        on_exit {
            # a request made when polling was stopped is still pending if the thread was not blocked; once the scope
            # has been removed, it cannot be requested again, and its release withdraws the request
            defer_thread_cancel(sub () {
                AutoLock al(sleep_m);
                remove poll_tid;
                remove poll_scope;
            });
            scope.release();
        }

        # cancellation can also be raised between the statements of the loop, where the loop itself is checked for
        # cancellation, so it is handled for the whole loop
        try {
            pollLoop();
        } catch (hash<ExceptionInfo> ex) {
            # the polling loop's own scope is requested when polling is stopped
            if (scope.isOwn(ex) && stop_flag) {
                return;
            }
            rethrow;
        }
    }

    #! Polls until polling is stopped
    private pollLoop() {
        while (!stop_flag) {
            try {
                verifyWatchAccount();
                # the commit object of the poll: valid while pollOnce() runs, unless the subclass commits per item
                # (AbstractOrderedWatchDataProvider); passed only to the provider's own step (qore#7032)
                WatchCheckpointCommit commit(self);
                if (!item_commits) {
                    AbstractWatchDataProviderBase::openCommit(commit, False);
                }
                on_exit {
                    # the client can be replaced before the next look; the old one must not be kept until then
                    remove service_client;
                    AbstractWatchDataProviderBase::closeCommit(NOTHING);
                }
                pollOnce(commit);
            } catch (hash<ExceptionInfo> ex) {
                # the request of the polling loop's scope made when polling is stopped is handled by pollThread(); it
                # is not a polling error
                if (poll_scope && poll_scope.isOwn(ex) && stop_flag) {
                    rethrow;
                }
                logPollError(ex);
            }

            # Wait for next poll interval with instant wakeup on stop; the cancellation requested when polling is
            # stopped is handled by pollThread()
            AutoLock al(sleep_m);
            if (!stop_flag) {
                sleep_cond.wait(sleep_m, poll_interval_secs * 1000);
            }
        }
    }

    #! Notifies observers of an event; the notification is not interrupted when polling is stopped
    /** @param event_id the event ID
        @param data_ the event data

        @throw OBSERVER-NOTIFICATION-ERROR one or more observers failed to handle the event; see
        @ref DataProvider::Observable::notifyObservers() "Observable::notifyObservers()"

        @since DataProvider 3.8
    */
    notifyObservers(string event_id, hash<auto> data_) {
        defer_thread_cancel(sub () {
            DelayedObservable::notifyObservers(event_id, data_);
        });
    }

    #! Returns the ordering of this provider's upstream feed
    /** Used to tell an ordered feed from an unordered one without having to read the implementation.

        The default is @ref WSO_UNKNOWN, which declares that the upstream ordering has not been
        established and that the provider therefore offers no ordering guarantee; every provider
        that raises events representing an ordered feed must override this.

        @since DataProvider 3.6
    */
    string getSourceOrdering() {
        return WSO_UNKNOWN;
    }

    #! Returns @ref True if this provider dispatches events in ascending source order
    /** The default is @ref False, because a provider that implements @ref pollOnce() itself
        dispatches in whatever order its upstream API returned. Providers using
        @ref DataProvider::AbstractOrderedWatchDataProvider "AbstractOrderedWatchDataProvider" get an
        ascending guarantee from the shared template.

        @since DataProvider 3.6
    */
    bool hasAscendingDispatch() {
        return False;
    }

    #! Performs a single polling operation
    /** Subclasses must implement this method, or @ref DataProvider::AbstractWatchDataProviderBase::pollOnce() "pollOnce(WatchCheckpointCommit)", to fetch records and call
        @ref notifyObservers() for each new record; the default implementation throws \c WATCH-PROVIDER-ERROR.

        @par Ordering obligation
        An implementation whose events represent an ordered feed must dispatch them in ascending
        source order and must advance its cursor only after a successful dispatch, stopping the cycle
        at the first failure rather than continuing with later items — continuing advances a
        monotonic cursor past the failed item and drops it. An implementation that cannot meet that
        obligation must declare @ref WSO_UNORDERED (its events have no comparable order) or
        @ref WSO_UNKNOWN (its ordering is unverified, so consumers must not assume one).

        @ref DataProvider::AbstractOrderedWatchDataProvider "AbstractOrderedWatchDataProvider"
        implements these obligations once; prefer it over implementing this method directly.
    */
    private pollOnce() {
        throw "WATCH-PROVIDER-ERROR", sprintf("watch provider %y implements neither pollOnce() nor "
            "pollOnce(WatchCheckpointCommit)", self.className());
    }

    #! Performs a single polling operation, with the object that stores the provider's checkpoint in it
    /** The polling thread calls this method; the default implementation calls @ref pollOnce().  A provider that stores
        its checkpoint with @ref DataProvider::WatchCheckpointCommit "WatchCheckpointCommit" (one whose class sandboxed
        code declares) implements this method instead of @ref pollOnce(); the object is valid only while this call
        runs, on the polling thread, and can commit several checkpoints (one after each item that was delivered), see
        @ref watch_checkpoint_commit.

        @param commit the object that stores the provider's checkpoint in this poll; it must not be given to code that
        must not store the checkpoint, such as the provider's observers

        @since DataProvider 3.13
    */
    private pollOnce(WatchCheckpointCommit commit) {
        pollOnce();
    }

    #! Called when a polling error occurs
    /** Override this method to provide custom error logging.

        The default implementation silently ignores errors.

        @param ex the exception information
    */
    logPollError(hash<ExceptionInfo> ex) {
        # Default: ignore; subclasses should override for proper logging
    }

    #! Called during shutdown to cancel any in-flight polling operation
    /** The polling thread is cancelled after this method is called, which ends blocking operations in it, such as
        HTTP requests, at once; override this method only to release resources that the polling operation uses
        exclusively.  A REST client shared with other data providers must not be closed here: closing a
        @ref restclientiointro "RestClientIo" shuts down its connection manager for good, so every
        later request of the other data providers would fail.

        The default implementation does nothing.

        @since DataProvider 3.4
    */
    private cancelPollOperation() {
        # Default: no-op; subclasses should override to cancel in-flight requests
    }

    #! Returns @ref True if the stop flag is set
    /** Useful for subclasses to check during long-running pollOnce() operations
    */
    bool isStopping() {
        return stop_flag;
    }

    #! Persists a provider-owned checkpoint, if persistence has been configured
    /** The persistence callback must not return until the checkpoint is durable. Exceptions are
        propagated so a provider cannot silently advance beyond a checkpoint that was not stored.

        A class that sandboxed code declares cannot call this method; it stores its checkpoint with the
        @ref DataProvider::WatchCheckpointCommit "WatchCheckpointCommit" object of its step (see
        @ref watch_checkpoint_commit).

        @note The callback is configured before polling starts and is immutable while the polling
        thread is active.
    */
    private persistCheckpoint(hash<auto> checkpoint) {
        if (current_account_digest.val()) {
            date now_ts = now_us();
            checkpoint = {} + checkpoint + {
                "account_digest": current_account_digest,
                "position_time": now_ts,
            };
            restored_position_time = now_ts;
        }
        if (checkpoint_saver) {
            # a checkpoint is stored completely, even if polling is stopped while it is being stored
            defer_thread_cancel(checkpoint_saver, checkpoint);
        }
    }

    #! Returns a canonical identifier for the account this watch is polling, or @ref nothing if not account-marked
    /** Overridden by watch providers whose stored position belongs to a specific remote account.
        The returned value is hashed immediately with SHA-256 and neither the raw value nor its digest is ever
        stored in plaintext or logged.

        If querying the service fails transiently (network error, 5xx, 429, etc.), this method must throw so
        the polling loop retries on the next cycle without dropping the stored position or reporting events.
        If the service refuses the account query permanently (for example, a Dropbox app lacking the
        \c account_info.read scope), the watch likewise keeps its stored position and does not poll until the
        connection permissions are fixed.

        @since %DataProvider 3.76
    */
    private *string getWatchAccountIdentityImpl() {
        return NOTHING;
    }

    #! Resets the provider's in-memory cursor/position state so the next poll begins afresh as at a first start
    /** Overridden by watch providers that override @ref getWatchAccountIdentityImpl() or recover from
        service-refused positions.

        @since %DataProvider 3.76
    */
    private resetWatchPositionImpl() {
        # default no-op
    }

    #! Returns the timestamp of the current stored position if known by the subclass, or @ref nothing
    private *date getWatchPositionTimeImpl() {
        return NOTHING;
    }

    #! Returns the previous stored position timestamp (captured before a subclass overwrites it via persistCheckpoint)
    private *date getRestoredWatchPositionTime() {
        return restored_position_time ?? getWatchPositionTimeImpl();
    }

    #! Verifies the connection account identity once before the first poll
    private:internal verifyWatchAccount() {
        if (account_verified) {
            return;
        }
        *string raw_id = getWatchAccountIdentityImpl();
        if (!raw_id.val()) {
            account_verified = True;
            remove restored_checkpoint;
            return;
        }
        # Hash immediately; neither raw_id nor digest is ever logged
        string digest = raw_id.toSHA256();
        current_account_digest = digest;
        account_verified = True;
        *hash<auto> cp = remove restored_checkpoint;
        if (cp) {
            if (!restored_account_digest.val()) {
                # Existing checkpoint without account_digest: resume without loss and persist the digest
                persistCheckpoint(cp);
            } else if (restored_account_digest != digest) {
                *date prev_time = restored_position_time ?? getWatchPositionTimeImpl();
                date restart_time = now_us();
                resetWatchPositionImpl();
                remove restored_position_time;
                logWatchRestart(LoggerLevel::INFO, sprintf("watch provider %y restarted from a fresh position: "
                    "connection account changed", self.className()));
                callRestartedHandler(<WatchRestartInfo>{
                    "reason": WRR_ACCOUNT,
                    "previous_position_time": prev_time,
                    "restart_time": restart_time,
                });
            }
        }
    }

    #! Handles a service-refused position, resetting once and guarding against consecutive-refusal loops
    /** @param detail a short, non-sensitive description of why the service refused the position

        @return @ref True if the position was reset and the caller should begin afresh; @ref False if a reset was
        already attempted without an intervening successful poll (the caller must treat this as an ordinary error)

        @since %DataProvider 3.76
    */
    private bool handleRefusedWatchPosition(string detail) {
        if (refused_reset_pending) {
            return False;
        }
        refused_reset_pending = True;
        *date prev_time = restored_position_time ?? getWatchPositionTimeImpl();
        date restart_time = now_us();
        resetWatchPositionImpl();
        remove restored_position_time;
        logWatchRestart(LoggerLevel::WARN, sprintf("watch provider %y restarted from a fresh position: stored "
            "position was refused by the service (%s)", self.className(), detail));
        callRestartedHandler(<WatchRestartInfo>{
            "reason": WRR_REFUSED,
            "previous_position_time": prev_time,
            "restart_time": restart_time,
        });
        return True;
    }

    #! Notifies the restart handler for a position reset already performed by the subclass (e.g. IMAP UIDVALIDITY)
    private notifyWatchPositionReset(string reason, string detail, *date prev_time) {
        date restart_time = now_us();
        logWatchRestart(reason == WRR_ACCOUNT ? LoggerLevel::INFO : LoggerLevel::WARN,
            sprintf("watch provider %y restarted from a fresh position: %s", self.className(), detail));
        callRestartedHandler(<WatchRestartInfo>{
            "reason": reason,
            "previous_position_time": prev_time,
            "restart_time": restart_time,
        });
    }

    #! Returns True if a refused-position reset is awaiting its first successful poll
    private bool isRefusedWatchResetPending() {
        return refused_reset_pending;
    }

    #! Clears the consecutive-refusal guard once a poll succeeds with the current position
    private noteWatchPositionSucceeded() {
        refused_reset_pending = False;
    }

    #! Logs a watch restart at the given logger level (never logs tokens, credentials, or digests)
    private:internal logWatchRestart(int level, string msg) {
        if (self instanceof Logger::LoggerWrapper) {
            cast<Logger::LoggerWrapper>(self).log(level, "%s", msg);
        }
    }

    #! Invokes the restart handler, if any, outside of provider locks; handler errors are logged and ignored
    private:internal callRestartedHandler(hash<WatchRestartInfo> info) {
        *code<nothing(hash<WatchRestartInfo>)> handler = restarted_handler;
        if (!handler) {
            return;
        }
        try {
            handler(info);
        } catch (hash<ExceptionInfo> ex) {
            logPollError(ex);
        }
    }

    #! Durably stores the provider's checkpoint with the given commit object (qore#7032)
    /** Called by @ref DataProvider::WatchCheckpointCommit::commit() "WatchCheckpointCommit::commit()"; stores the
        checkpoint through the saver that the host configured with @ref setCheckpointPersistence(), as
        @ref persistCheckpoint() does; it does nothing if no saver is configured.

        Refused unless all of the following hold:
        - \a commit is the object that the base class passed to the provider's current step (@ref DataProvider::AbstractWatchDataProviderBase::pollOnce() "pollOnce(WatchCheckpointCommit)"
          or @ref DataProvider::AbstractOrderedWatchDataProvider::advanceWatchCursor() "advanceWatchCursor(hash<WatchItemInfo>, WatchCheckpointCommit)") of this provider: an object kept after its
          step, one that another provider's step received, and one created otherwise are refused
        - the call is made on the provider's polling thread
        - for an item of an @ref DataProvider::AbstractOrderedWatchDataProvider "AbstractOrderedWatchDataProvider",
          no commit was made for it yet (also one that failed: the cycle stops at the item, which is retried)
        - polling is not being stopped (@ref isStopping())
        - the checkpoint is plain data: no object, closure or call reference at any depth; the saver receives an
          untyped copy of it (\c hash<auto> and \c list<auto>), so that no type of the provider's code reaches the
          host's store
        - its serialized form has at most @ref WatchCheckpointMaxSize bytes

        The checks apply to every caller, also the code of a trusted class.  No checkpoint can be committed while one is
        being stored, also by the saver.

        @param commit the commit object
        @param checkpoint the provider-owned checkpoint

        @throw WATCH-CHECKPOINT-ERROR a condition above does not hold
        @throw any exception of the saver: the checkpoint was not stored

        @since DataProvider 3.13
    */
    commitWatchCheckpoint(WatchCheckpointCommit commit, hash<auto> checkpoint) {
        if (!current_commit || commit != current_commit) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("the checkpoint commit object is not valid for watch provider %y: "
                "only the object that the provider's current step received is", self.className());
        }
        {
            AutoLock al(sleep_m);
            if (!poll_tid || poll_tid != gettid()) {
                throw "WATCH-CHECKPOINT-ERROR", sprintf("the checkpoint of watch provider %y can only be committed by "
                    "its own polling thread", self.className());
            }
            if (stop_flag) {
                throw "WATCH-CHECKPOINT-ERROR", sprintf("the checkpoint of watch provider %y cannot be committed "
                    "while polling is stopped", self.className());
            }
        }
        if (commit_per_item && commit_done) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("a commit was already made for this item of watch provider %y; "
                "an item commits once (a failed commit stops the cycle and the item is retried)", self.className());
        }
        hash<auto> plain = AbstractWatchDataProviderBase::plainCheckpointValue(checkpoint, "checkpoint");
        int size = Serializable::serialize(plain).size();
        if (size > WatchCheckpointMaxSize) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("the checkpoint of watch provider %y has %d bytes serialized; "
                "the limit is %d", self.className(), size, WatchCheckpointMaxSize);
        }
        # no other commit while it is stored, also by the saver; a failed commit uses up the item's commit too, as the
        # cycle stops at it
        if (commit_per_item) {
            commit_done = True;
        }
        remove current_commit;
        on_exit current_commit = commit;
        # the saver of the host, also if a subclass declares a method of the same name
        AbstractWatchDataProviderBase::persistCheckpoint(plain);
    }

    #! Makes the given commit object the valid one: called by the base classes for the step that they pass it to
    /** @param commit the commit object
        @param per_item True for the step of one item, which commits once

        @return the commit object that was valid before, to be restored with closeCommit()
    */
    private *WatchCheckpointCommit openCommit(WatchCheckpointCommit commit, bool per_item) {
        *WatchCheckpointCommit prev = current_commit;
        current_commit = commit;
        commit_per_item = per_item;
        commit_done = False;
        return prev;
    }

    #! Makes the given commit object, if any, valid again, for the poll (not per item)
    private closeCommit(*WatchCheckpointCommit prev) {
        current_commit = prev;
        commit_per_item = False;
        commit_done = False;
    }

    #! Makes the provider commit per item, not per poll: called by the constructor of
    #! AbstractOrderedWatchDataProvider
    private useItemCommits() {
        item_commits = True;
    }

    #! Returns an untyped copy of the value (hash<auto> and list<auto> containers); throws WATCH-CHECKPOINT-ERROR if it
    #! is not plain data
    private:internal static auto plainCheckpointValue(auto v, string path) {
        switch (v.typeCode()) {
            case NT_LIST: {
                list<auto> rv = ();
                int i = 0;
                foreach auto e in (v) {
                    push rv, AbstractWatchDataProviderBase::plainCheckpointValue(e, sprintf("%s[%d]", path, i++));
                }
                return rv;
            }
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (v.pairIterator()) {
                    rv{i.key} = AbstractWatchDataProviderBase::plainCheckpointValue(i.value, sprintf("%s.%s", path,
                        i.key));
                }
                return rv;
            }
            case NT_OBJECT:
            case NT_CLOSURE:
            case NT_CALLREF:
                throw "WATCH-CHECKPOINT-ERROR", sprintf("a watch checkpoint must be plain data, but %s is a value of "
                    "type %y", path, v.fullType());
        }
        return v;
    }

    #! Makes the copy a provider of its own (qore#7032)
    /** The data provider framework copies providers (a child provider made from a template, for example).  A copy
        does not keep the saver that the host configured for the original with @ref setCheckpointPersistence(), so
        that its watch cycle cannot store its checkpoints in the original's place in the host's store: the host
        configures one for the copy before it starts.  The copy has polling state of its own and has not started, so
        that stopping or destroying it does not stop, cancel or wait for the original's polling.

        A subclass whose members hold state that a copy must not share (a connection that its polling uses, for
        example) gives the copy its own in its copy() method.
    */
    copy() {
        remove checkpoint_saver;
        remove restarted_handler;
        remove restored_account_digest;
        remove restored_position_time;
        remove restored_checkpoint;
        remove current_account_digest;
        account_verified = False;
        refused_reset_pending = False;
        wg = new WaitGroup();
        sleep_m = new Mutex();
        sleep_cond = new Condition();
        stop_flag = False;
        started = False;
        remove poll_tid;
        remove current_commit;
        remove service_client;
        commit_per_item = False;
        commit_done = False;
    }

    #! Restores a provider-owned checkpoint
    /** Subclasses override this method to validate and apply their checkpoint format.

        The default implementation rejects non-empty checkpoints because silently ignoring state
        would give a false durability guarantee.
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (checkpoint) {
            throw "WATCH-CHECKPOINT-ERROR", sprintf("watch provider %y does not support checkpoints",
                self.className());
        }
    }

    #! Returns @ref True if an option has the value that is set on the action that the provider is made for
    /** To be called in a constructor.  A provider whose stream identity has an option that the values of its action did
        not reach before must leave such a value out of the identity, or its stored checkpoint is not found any more.

        @param name the name of the option
        @param value the value that the constructor got for it

        @since DataProvider 3.70
    */
    private static bool isActionValue(string name, auto value) {
        auto action_value = DataProviderDataContextHelper::getHash(){name};
        return exists value && exists action_value && string(value) == string(action_value);
    }

    #! Returns the configuration that defines which logical stream this provider follows
    /** A framework storing checkpoints must key them by the stream they belong to, and only the
        provider knows which of its options define that stream.  Without this, an embedder can only
        key on the whole configuration, which makes editing an operational option — the poll interval,
        whether attachments are fetched, whether consumed items are removed — look like a different
        stream: the checkpoint becomes unreachable and the next poll rescans from the beginning.  For
        a mailbox watch that means redelivering the entire mailbox after an ordinary tuning change.

        Conversely, a key that ignores configuration entirely resumes one stream's cursor against
        another: changing the search criteria would resume at a position established under the
        previous criteria and silently skip everything older than it that the new criteria match.

        Providers therefore declare only the options that define the stream itself — the mailbox, the
        search criteria, the scan origin — and omit everything that only affects how the stream is
        polled or what is done with an item after delivery.  Values must be the configured values, not
        expanded runtime values, so that rotating a credential does not look like a new stream.

        @return the stream-defining configuration, or @ref NOTHING if this provider does not declare
        one, in which case the embedder has no choice but to fall back to the whole configuration

        @note Implementations must report configuration fixed at construction time, so that this can
        be called from any thread without synchronization; it is normally called alongside
        @ref setCheckpointPersistence(), before the polling thread exists.

        @note For a provider whose class sandboxed code declares, the identity is that code's: a host keys its
        checkpoints by its own registration of the provider and uses the identity only within it (see
        @ref setCheckpointPersistence())

        @see setCheckpointPersistence()

        @since DataProvider 3.6
    */
    *hash<auto> getWatchStreamIdentity() {
        return getWatchStreamIdentityImpl();
    }

    #! Returns the configuration that defines which logical stream this provider follows
    /** The default implementation returns @ref NOTHING; every watch provider that keeps a cursor
        should override this method.

        @return the stream-defining configuration, or @ref NOTHING if not declared

        @see getWatchStreamIdentity()

        @since DataProvider 3.6
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        # intentionally empty: no declared stream identity
    }
}

}
