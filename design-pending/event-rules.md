# Event Rules, Obligations and Working Calendars

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Draft of 2026-12-29, proposed for Qore 3.1. See [the in-memory implementation](../design/obligations.md) for the current subset.

## 1. Summary
A supplier's price file is due at 06:00 on working days. Today nothing arrives. Who notices, and when?

A program that only reacts to events never notices, as there is no event. The same is true of a sensor that goes silent.
This design proposes three parts, which can be used separately:

|!Part|!Question|!State
|**Working calendar** (section 5)|which instant is "06:00 on the next working day in Prague"?|none
|**Obligations** (section 6)|something is due that no event announced: did it arrive, late or not at all?|durable, in a database
|**Event rules** (sections 7 and 8)|what do the events of the last minutes say: averages, "true for 5 minutes", "silent for 10 minutes"?|in memory, bounded

The first use case is the monitoring of deliveries. All names of the API below are proposals:
```qore
class DeliveryObserver inherits DataProvider::Observer {
    update(string event_id, hash<auto> event) {
        switch (event_id) {
            case "overdue": tell_person_in_charge(event); break;    # due, nothing arrived
            case "late": note_late_delivery(event); break;          # event.warned: was "overdue" raised before?
            case "corrected": withdraw_warning(event); break;       # it had arrived in time after all
        }
    }
}

ObligationMonitor sub make_monitor(AbstractDatasource ds) {
    WorkCalendar calendar(<WorkCalendarInfo>{"id": "prague-office",
        "time_zone": "Europe/Prague", "holidays": {"2027-01-01": "New Year"}});
    # plan version 1; a delivery counts for the day from 12 hours before the deadline
    CalendarObligationSource expected(1, (<DailyDeadlineInfo>{"id": "supplier-42/prices", "calendar": calendar,
        "time": "06:00:00", "opens": 12h, "warn_after": 10m},));
    ObligationMonitor monitor(new SqlObligationStore(ds, "deliveries"), expected);
    monitor.registerObserver(new DeliveryObserver());
    monitor.observersReady();
    return monitor;
}

# called when a file arrives
sub on_file(ObligationMonitor monitor, string file_id, date arrived) {
    monitor.arrived(<ObligationArrival>{"id": file_id, "obligation": "supplier-42/prices", "arrived": arrived});
}
```

Conditions of rules are DPQL, as in the `filter-records` action. DPQL gets no syntax for time: a condition says
something about one record, and nothing evaluates it when no record comes.

## 2. What exists
|!Area|!Today
|Stages|`AbstractDataProcessor` has `submit()`, `flush()` and `discardPending()`. A stage has no way to act at a given time
|`DataProviderPipeline`|each queue has one thread, which processes its records in order without the pipeline's lock. It waits without a time limit when it has no data. Queues are created with a size of one entry
|Start and end of a run|the threads start with the first data, not before. `flush()` runs only when `waitDone()` ends the run, so a stream that never ends is never flushed
|Errors|an error of a stage aborts the whole pipeline
|`AbstractAnalyticsProcessor`|windows of N **records** for each field, not of time, and not for each key. `QoreRollingStatsProcessor` in `DataProviderML` is the same in this respect
|`QoreGroupByProcessor`|groups by key, gives its result at the flush, has no limit on the number of groups
|`QoreFilterRecordsProcessor`|takes a DPQL condition as an expression or text; the model for conditions here
|DPQL|a field that the record does not have raises an error; `exists @field` tests it. `now()` reads the clock of the host
|`Observable`, `Observer`|push events; an error of an observer reaches the source (`OBSERVER-NOTIFICATION-ERROR`)
|`AbstractWatchDataProviderBase`|polls a source and stores a checkpoint of up to 64 KiB after delivery, so it delivers at least once
|`SqlUtil`|updates return the number of rows; `RestartableTransaction`, `is_commit_outcome_unknown()`
|Calendars|time zones and local time rules in `TimeZone`; no working days or holidays (`GoogleCalendarDataProvider` is a client of a service)

## 3. Three different kinds of absence
|!Case|!Example|!What must be known|!Part
|after an event|sensor 7 sent readings and stops|the last event|absence rule
|answer missing|an order was confirmed, no shipment in 2 hours|the first event|absence rule with a start condition; an obligation, if it must survive a restart
|before any event|the file for today never came|a **list of what is expected**, from a calendar or a table of orders|obligation

An absence rule cannot find a sensor that never sent anything: it does not know that it exists. If the list of sensors
is known, each is an obligation. This is why the obligations are not a stage of a pipeline.

## 4. Clock
The clocks live in `DataProvider`. The monitor and pipelines will take an optional clock and default to
`SystemClock`. Pipeline metrics continue to measure real elapsed time.
```qore
public class AbstractClock {
    abstract date now();            # the current date and time
    abstract int monotonicUs();     # elapsed time in microseconds; never goes back
    # waits until the condition is signaled or the elapsed time is reached; no time means no limit
    abstract waitUntil(Condition cond, Mutex lock, *int due_us);
    finishWaiter();                 # each worker calls this on exit
}
```

`SystemClock` uses `now_us()`, `clock_get_monotonic_us()` and `Condition::wait()` with the remaining time, rounded
**up** to a millisecond, as a wait of 0 means "no limit" there. A wait can end early, so the caller tests its condition
again; a time that has passed returns at once.

`ManualClock` is for tests. `advance(2h)` goes from one deadline to the next: it sets the time, wakes *all* threads that
wait for this deadline or an earlier one, and goes on when each of them waits again, or has ended, also by an exception.
Each worker installs `on_exit clock.finishWaiter();` before its loop. A failed or forgotten handoff raises
`CLOCK-WAITER-TIMEOUT` with the worker's thread ID after a real-time limit (default 10 seconds per group).
The clock remains at that deadline. A test drives the clock outside all worker locks and waits for registration
before advancing. `setTime(wall, elapsed_us)` wakes due workers without joining them. It can correct the wall
clock backwards but cannot reduce elapsed time. The proposed `DataProviderPipeline::waitIdle()` waits until the submitted records are through all queues, without ending the run.

**Which time for what:** rules measure durations, so they use elapsed time, and a corrected system clock does not fire
them. Obligations are due at a date and time, so they use `now()`. On Linux, elapsed time (`CLOCK_MONOTONIC`) stops
while the host is suspended; a rule then fires later by that time.

## 5. Working calendar

[WorkCalendar 1.0](../design/work-calendar.md) implements the first step. Range enumeration,
calendar intersections and alternate gap and overlap policies below remain proposals.

A module of its own, `WorkCalendar`, without a dependency on `DataProvider`. A calendar is a value that does not change:
ID, time zone, days of the weekend, holidays, extra working days (a Saturday that is worked).

|!Method|!Result
|`isWorkingDay(day)`, `workingDays(from, to)`|also the reason of a free day: weekend, holiday with its name
|`addWorkingDays(day, n)`, `nthWorkingDay(year, month, n)`|a day; a negative `n` counts back, from the end of the month
|`resolve(day, time)`|the instant, with the policies below
|`WorkCalendar::combine(zone, list)`|a day is worked if it is worked in all calendars, for supplier and recipient; the zone for `resolve()` is given

A day is a string such as `2027-01-04`, as it is a day in the calendar and not an instant. Midnight would be a bad
substitute: there are days without one. An extra working day wins over a holiday, and a holiday over the weekend.

**Local times that do not exist or exist twice.** In most zones this is 02:30, but it can be any time: in Samoa, 30
December 2011 did not exist at all, and neither did its 06:00. `TimeZone::date()` always gives a result, and its rule
depends on the zone:

|!Local time|!`TimeZone::date()` today|!Proposed default|!Other choices
|02:30 on 2026-03-29 in Prague (skipped)|01:30 +01:00, an hour **before**|03:00 +02:00, the first instant after the gap|skip this occurrence, error
|01:30 on 2026-03-29 in Dublin (skipped)|02:30 +01:00, an hour **after**|02:00 +01:00, the first instant after the gap|the same
|02:30 on 2026-10-25 in Prague (twice)|the second|the first|the second, error
|01:30 on 2026-10-25 in Dublin (twice)|the first|the first|the second, error

A deadline needs a rule that is the same in all zones, so `resolve()` looks for all instants with this local time: it
tries the UTC offsets that the zone has around the day, and keeps those that give the local time back. A trial in Qore
code gives the proposed defaults for these four cases, and the right number of instants for each quarter of an hour of a
year in seven zones. The result says whether the time was moved or ambiguous. A day that does not exist in the zone is
not a working day. For a deadline on a free day, a schedule skips the occurrence or takes the next or the previous
working day.

**Holidays** are given by the application, from its table or a file. Qore ships no lists of national holidays, as they
change, and a wrong list is worse than none.

## 6. Obligations
### 6.1 Model
An *obligation* is a standing expectation (`supplier-42/prices`). An *occurrence* is one case of it (the file of 4
January). The store has one record for each occurrence:

|!Field|!Meaning
|`scope`, `obligation`, `occurrence`|identity; the occurrence is the **nominal** day or an order number, never the instant, so it stays the same if the deadline moves
|`opens`, `due`, `warn_at`|instants in UTC, for calculation and for people the local time and the zone
|`deadline_version`, `plan_version`|how often the deadline changed, and with which version of the plan it was calculated
|`state`|`expected`, `overdue`, `fulfilled`, `cancelled`
|`warned`|when "overdue" was raised for this version of the deadline
|`arrived`, `arrival_id`|when it arrived, with what
|`revision`|increased with each change of the record
|`data`|small data of the application (who is responsible), returned in each event and not interpreted

Occurrences come from `CalendarObligationSource` (daily, on given days of the week, or on the n-th working day of the
month), from an `AbstractObligationSource` of the application with `getOccurrences(from, to)`, such as a table of orders
with promised dates, or one at a time from `monitor.expect()`.

### 6.2 Events
|!Event|!When
|`overdue`|nothing has arrived at `warn_at` (due time plus `warn_after`)
|`on-time`|arrived not later than `due`; 06:00:00.000000 is in time
|`late`|arrived after `due`. `warned` tells "delivered late" (06:05, no warning yet) from "arrived after the warning" (06:20)
|`corrected`|"overdue" or "late" was raised, but it had arrived in time: the message about it was late, not the delivery
|`withdrawn`|"overdue" was raised, and then the deadline was moved into the future
|`cancelled`|the occurrence is no longer expected; `warned` tells if somebody must be told
|`unmatched`|an arrival that belongs to no occurrence, or to one that was fulfilled before (`reason`)

Each event has the due time, the time at which it was raised, and `recovered` (raised later than planned because no
monitor was running). `closes` is the ID of the earlier event that it replaces, such as the "overdue" that a "late"
ends.

A change of an occurrence raises at most one event, and its ID is the identity of the occurrence and the new `revision`.
An `unmatched` event has the obligation and the arrival ID instead; occurrence and due time are empty.

### 6.3 Matching arrivals
An arrival can name its occurrence. If it does not, its **arrival time** decides: the time from one `opens` to the next
belongs to one occurrence, fulfilled or not. So a file on Tuesday at 05:00 is Tuesday's, also if Monday's is missing.
The choice does not depend on the order of the calls. If the periods of two deliveries overlap, arrivals must name them.
- **The same arrival again:** the arrival ID is unique for each obligation; nothing changes.
- **A second arrival for a fulfilled occurrence:** the earlier time counts, and the ID decides between equal times. If
  the new one is earlier, it takes the place, and "late" can become `corrected`. If not, it is recorded and raises
  `unmatched`. The one that lost its place stays with this occurrence.
- **No occurrence:** the arrival is stored. If the plan does not reach its time yet, it waits without an event;
  otherwise it is `unmatched`. When occurrences are added or moved, stored arrivals without one are matched again.
- **Two nominal days with one deadline** (Saturday and Sunday moved to Monday): only the one nearest to the deadline is
  kept.

Whether a file is complete and valid is decided by the application before it calls `arrived()`.

### 6.4 When deadlines change
The monitor plans occurrences ahead (default 7 days, and at least the next one). The plan has a **version**, a number
that the application increases when it changes the times or the calendar. If 06:00 becomes 07:00, or a holiday is added,
open occurrences are compared with the new plan, and `deadline_version` of a moved one increases. If "overdue" was
raised and the new `warn_at` is in the future, `withdrawn` is raised, the state is `expected` again, and a new warning
is possible. Occurrences that are no longer expected are `cancelled`; fulfilled ones are not changed.

A program with an older plan version than the stored one does not plan, but evaluates with the stored plan, and logs
this. The same version with another content is refused, as somebody forgot to increase it.

### 6.5 Contract of the durable state
An interface, `AbstractObligationStore`, with `SqlObligationStore` as the first implementation (module of its own,
through `SqlUtil`) and one in memory for tests. The first supported database is PostgreSQL with `READ COMMITTED`; others
follow when the tests of section 13 pass there.
1. **One change at a time for each obligation.** The store has one *plan row* for each scope and obligation: plan
   version, how far it is planned, how far the sources were checked. Each transaction that plans, matches or warns first
   updates this row, which locks it, and only then reads and decides. So an arrival and a warning at the same moment, or
   two programs that plan the same days, come one after the other. Obligations do not wait for each other, and no leader
   is needed.
2. **What is in one transaction:** the changed occurrences, the arrival, the events that follow, and the receipt (rule
   3). For planning, also the new end of the plan, so no day is left out. The source is read *before* the transaction;
   if another program has planned meanwhile, it is read again. Occurrences, arrivals and events have unique keys as a
   second safeguard.
3. **Unknown result of a commit** (connection lost). Each operation has an ID, which is stored with its result as a
   receipt. The store repeats the operation with the same ID: if the receipt exists, it gives the stored result; if the
   first transaction still runs, the plan row makes it wait; if it was rolled back, the operation is done now. Later
   changes by others do not matter. Receipts are kept for a day (option), and no operation is repeated for longer than
   half of that.
4. **Arrivals:** `arrived()` returns only after the commit, so a source with a checkpoint moves on only when the arrival
   is safe.
5. **Events are delivered at least once.** A sender reserves an event for a limited time (default 1 minute) with a
   random token, sends it, and marks it as sent, or for a later attempt, only if the token is still the same. If a
   sender dies, another one sends the event after that time.
6. **Order:** only the earliest unsent event of an occurrence can be reserved. So the *first successful* delivery of
   each event is in order, and a failing one holds back only its occurrence. A sender that was paused can still deliver
   an old event again after a newer one: observers ignore an occurrence's event with a `revision` that is not higher
   than the last one.
7. **One receiver.** The observers of a scope count as one: an event is sent when all have accepted it, and sent again
   to all if one fails. Every program that uses the scope registers the same observers; a monitor without observers
   sends nothing. For independent receivers, one observer writes to a queue.
8. **Clocks of several hosts** can differ. This moves a warning by the difference, or gives a duplicate, not a loss.
9. **Retention:** finished occurrences are deleted after a time (default 90 days), with their arrivals and sent events;
   never with an event that is not sent. The plan row keeps the limit. An arrival from before it is `unmatched` with the
   reason `expired`, as nobody can tell any more if it is new. The recognition of duplicates ends there.

If the database is not available, the monitor logs an error, tries again with growing pauses, and `getStatus()` shows
it. `arrived()` raises the error, so the source keeps the event.

### 6.6 After downtime
The program was down from 05:00 to 09:00. At the start, the monitor plans from where the last plan ended, in blocks of
10,000 occurrences. The sources deliver what they missed. After the commit of its arrivals, a source reports with
`sourceChecked(obligation, source, until)` that it has given everything up to a time. This is stored, for all programs. The name of a source stands for one stream of
arrivals: if this changes, the source needs a new name.

|!Meanwhile|!Result at 09:00
|arrived at 05:50|`on-time`, no false alarm
|arrived at 06:30|`late`, with `warned` false
|nothing arrived|`overdue`, with `recovered` true and the original due time

**How long warnings wait for the sources.** The store has the time up to which everything was evaluated. A monitor that
finds it more than 2 minutes old stores an *end of the recovery* (5 minutes from now) for the scope, unless there is one
for this gap. Until then, no program raises a warning for an obligation whose sources, named in the plan, have not all
reported past `warn_at`. A second start finds the same end and does not extend it. After it, warnings are raised in any
case.

**In normal running, a warning never waits** for a source. Every "overdue" event has `source_checked` for each source,
as the person who is told must know whether "the supplier did not deliver" or "we could not look".

### 6.7 Threads
One thread evaluates. It waits with `waitUntil()` for the earliest warning, at most a minute, and is woken by its own
arrivals and changes. The minute is needed as a corrected system clock and changes by other programs give no signal.
Other threads (default 4) call the observers, so one that hangs holds back neither the evaluation nor the other threads.

## 7. Timers in a pipeline
### 7.1 Which thread
**The thread of the queue runs the timers of its stages.** It waits with a time limit instead of without one. A stage
never sees two calls at the same time, so updates of a key are serialized without a lock, as records are today. Proposed
for `AbstractDataProcessor`:
```qore
    #! returns the rule time of the earliest timer in microseconds, or nothing
    *int getNextTimer() { return; }

    #! runs the timers that are due up to the given time, in the order of their times; emits records as submit() does
    runTimers(code<nothing(auto)> enqueue, int time_us) {}
```

Records that a timer emits go through the later stages, the output callback and the branches, like those of a flush. A
pipeline without timers works as today.

**First scope: one rule in the first queue.** Before it, only stages that do not hold back records (`DPC_TRANSFORM`,
`DPC_FILTER`); after it, any stages and branches. A second rule is a second pipeline with the same input. This is
checked at the start of a run. Rules in branches need an order over several queues, and come later if somebody needs
them.
- `DataProviderPipeline::start()` starts a run without data. Otherwise no timer runs before the first record.
- A pipeline with timers uses threads also with the option `synchronous`, as pipelines with metrics do today.
- A rule stage belongs to one pipeline: appending it twice and `copy()` of the pipeline are refused.

### 7.2 Which time a record has
The time of its **admission**: `submit()` takes the time and a number under the lock of the queue, before it waits for a
free place. Waiting calls get their places in this order. (Today the time for the metrics is taken after the wait.) The
time of its processing would raise false alarms: a reading that came in time and waited behind a slow stage would count
as missing.
- Before a record with time *t*, the timers due up to and including *t* run. If no record is admitted, those due up to
  now.
- All records of a block have the same time; an iterator is admitted block by block.
- A slow stage, or a branch that takes no more records, delays the timers **without a limit**, but does not change their
  results. Each event has the time when it was due and when it was raised, and the metrics show the largest delay.

### 7.3 Errors and the end of a run
One bad record must not end the monitoring. If a condition or a key cannot be evaluated (such as a missing field), the
record is counted and given to an error callback, the state of the key does not change, and the pipeline goes on. An
interrupt or a limit of a sandbox is not such an error and is handled as today. Errors of other stages abort the
pipeline as today, so the application must notice this and start it again.

`waitDone()` emits open windows as incomplete. Pending durations and absences are dropped without an event. `abort()`
drops everything. The next run starts with empty state, and a call that waited gets a new time there.

## 8. Event rules
Three stages in a new module `EventRules`, each with `key` (one or more fields) and a DPQL `condition`:
```qore
warm.append(new QoreHoldProcessor({
    "key": "sensor", "condition": "@temperature > 25", "for": 5m, "max_gap": 90s, "max_keys": 10000,
}));
silent.append(new QoreAbsenceProcessor({"key": "sensor", "within": 10m, "max_keys": 10000}));
warm.start();
silent.start();
```
- Durations are given in hours or smaller units; `1D` is refused, as a day can have 23 or 25 hours.
- **Limits:** what comes exactly at a limit is in time. A gap or an absence is *longer than* its limit, and its timer
  runs a microsecond after it. A duration is complete exactly at its end, before a record of the same time.
- `now()` in a condition is refused: it reads another clock, and nothing evaluates the condition when time passes.
- For event providers the module has an `Observer` that calls `submit()` of one or more pipelines. A record in a queue
  is lost if the process ends, although the source has moved on. What must not be lost goes to `arrived()`.

### 8.1 Windows of time
`QoreTimeWindowProcessor`: `size`, optional `every` for overlapping windows (`size` is a multiple of it), and
aggregates.
- **Boundaries:** a window contains its start and not its end. They are multiples of `every` in UTC, not the time of the
  first record, so windows of different keys and programs match. At most 24 hours; calendar days need the calendar.
- **Emitted** by the timer at the end, also if no more records arrive. A key without data in a window gives none, but
  `time_avg` counts a value that is still valid as data.
- **Partial windows** (started in the middle, ended by a flush) have `complete` false and `covered_from`. The stage
  reads the system clock and the elapsed time together at each boundary. If the system clock was changed, the open
  window ends after its elapsed time, and the next one, aligned again, is partial; after a change backwards, its times
  can overlap.
- **Averages:** `avg` is the average of the readings. `time_avg` weights each value by the time until the next reading,
  at most `max_gap`, also into the next window; `covered` tells for how much of the window a value was known. Example:
  20 at 10:00 and 30 at 10:04 in a window of 5 minutes give `avg` 25 and `time_avg` 22.
- Memory is constant for each key and part of a window (count, sum, minimum, maximum). Median and percentiles need the
  readings and come later, with a limit on samples.

### 8.2 True for a duration
`QoreHoldProcessor`: the condition was true for `for`, without interruption, and we have *seen* that.

A reading is valid for `max_gap` (required, smaller than `for`). So the coverage is defined: no gap is longer than
`max_gap`, and one reading can never fire the rule. With `min_readings`, it fires at the reading that completes the
number.

With `for` = 300 s and `max_gap` = 90 s, a trial with a clock set by hand gave ("90+" is a microsecond after 90):

|!Readings|!Result
|high at 0, then silence|dropped at 90+, no alarm; counted as `stale`
|high each 90 s: each gap exactly at the limit|`active` at 300
|high each 91 s|nothing; each reading starts again
|high, low at 180, then high each 60 s from 240|`active` at 540
|high each 60 s, low at 299|nothing
|high each 60 s, low exactly at 300|`active` at 300, `cleared` at 300: the time from 0 to 300 was complete, and the new value counts from 300
|high each 60 s until 300, silence, low at 900|`active` at 300, `stale` at 390+, `cleared` at 900
|the same, but high at 900, then silence|`active` at 300, `stale` at 390+ and 990+; still active
|high each 60 s with `min_readings` = 8|`active` at 420
|two sensors mixed, B low at 121|A fires at 300, B not
- **Reset:** one false reading ends a pending duration. For noisy values, put a window before it. A record with an error
  changes nothing and does not make the value fresh.
- **Fires once:** one `active` for each period. Repetition is up to the application.
- **Silence is not recovery:** an active alarm stays active and gives one `stale` event for each silence.
- **Cleared** when the condition is false. If there is a `clear_condition`, only this one counts while the alarm is
  active: with an alarm above 25 and a clear below 23, a reading of 24 changes nothing. Then the rule is armed again;
  `rearm_after` suppresses a new alarm for a time.

### 8.3 Absence after an event
`QoreAbsenceProcessor`: the first record of a key arms the timer, each later one restarts it. When the gap is longer
than `within`, `absent` is raised once; the next record gives `returned` with the length of the gap. With `start` and
`stop` conditions, the rule is "A without B within 2 hours"; a second A does not extend the time.

`within` must be longer than the interval in which the source is polled. If the source itself fails, all its keys become
absent at once, unless the application calls `suspend()` until it is back.

### 8.4 Limits
|!Limit|!Default|!When it is reached
|`max_keys`|10,000|a record with a **new** key is refused, counted, and `overflow` is raised, at most once a minute. Known keys go on
|size of a key; fields kept for the event (`keep`)|1 KiB; none, at most 4 KiB|as a record with an error; the fields are left out, and the event has `truncated`
|parts of a window (`size` / `every`)|60|refused by the constructor
|samples|none are kept|for later stages: refused with an event, never a wrong result

So the memory of a stage is at most `max_keys` times a fixed size, with one timer for each key. A key without state is
removed; one with pending or active state never is, as this would lose an alarm without a trace. An absence rule waits
for every key that it has seen; `forget_after` removes a key that was absent for so long, with an event `forgotten`.

### 8.5 Rules that survive a restart
For rules of hours, a later step adds a store for the state of each key, with times in UTC, as elapsed time means
nothing after a restart. A pending duration goes on only if the gap was not longer than `max_gap`; an absence starts
again. Two limits remain: the time of the last reading is not stored for each reading, so it can be too old, and a
change that was stored just before a crash can lack its event. What must be reported even if nobody was running is an
obligation, not a rule.

## 9. Failure cases
|!Case|!Behavior
|the host's clock jumps forward|obligations: early warnings, later `corrected` or `late`; rules: no false alarm, a partial window
|holiday entered at 05:00 on the day|`cancelled`, no warning
|holiday entered at 07:00, after the warning|`cancelled` with `warned` true
|deadline moved to 08:00, entered at 07:00 after the warning|`withdrawn`; a new "overdue" at 08:10 is possible
|an answer to a commit is lost, and another program changes the occurrence|the operation is repeated with its ID and gives the stored result
|observer always fails|sent again with pauses of up to 1 hour; `getStatus()` shows the oldest unsent event
|the monitor itself does not run|**nobody is told.** `getStatus()` gives the time of the last evaluation; something outside must check it; no program can solve this alone, and the documentation says so

## 10. Security and sandboxing
- Conditions are data, but regular expressions cost time. They run under the sandbox of the submitter, timers like a
  flush under that of the pipeline's creator. One submitter of a shared pipeline could use up `max_keys`, so give each
  its own.

- Restricted code cannot replace the clock or store of a monitor that it did not create (as for
  `setCheckpointPersistence()`), nor register observers unless it is given the monitor.
- `SqlObligationStore` uses the datasource that it is given, with bound values. `scope` separates applications, but is
  not a security boundary: who can write the tables can change all scopes.
- Keys and `data` can hold personal data: log messages have counts and IDs, not values, and retention deletes them.

## 11. Comparison
|!System|!What it does|!Difference here
|[Prometheus](https://prometheus.io/docs/prometheus/latest/configuration/alerting_rules/)|`for`: active in each evaluation for a time, "pending" before; `keep_firing_for` keeps an alert firing after the condition was last met, also against false recovery by missing data. [`absent()`](https://prometheus.io/docs/prometheus/latest/querying/functions/) for series that do not exist. A [server option](https://prometheus.io/docs/prometheus/latest/command-line/prometheus/) limits the outage after which the `for` state is restored|it evaluates at intervals, we at each record and timer; here silence does not clear an alarm; no option is needed for that
|[Flink `MATCH_RECOGNIZE`](https://nightlies.apache.org/flink/flink-docs-stable/docs/sql/reference/queries/match_recognize/)|patterns over ordered rows for each partition; `WITHIN` limits the time and the state. A match that takes longer is not in the result; the page describes no output for it. Its [CEP library](https://nightlies.apache.org/flink/flink-docs-stable/docs/libs/cep/) has a handler for partial matches that timed out, and handles late events by watermark|good for sequences (step 6); absence is the exception there and the main case here
|[Esper](https://esper.espertech.com/release-8.9.0/reference-esper/html/event_patterns.html)|absence as a pattern: `every A -> (timer:interval(5 min) and not B)`. The application can [control the time](https://esper.espertech.com/release-8.9.0/reference-esper/html/apiruntime.html) with `advanceTime`|the same two ideas (timer without input, clock from outside), as options of a stage instead of a language

In these pages, none has expected occurrences with calendars and durable identity. A monitoring service such as
[Healthchecks.io](https://healthchecks.io/docs/configuring_checks/) comes closest, with a schedule, a time zone and a
grace time.

## 12. Steps
|!Step|!Content|!Needs
|1|`WorkCalendar`|-
|2|clocks|-
|3|obligations with the store in memory|1, 2
|4|`SqlObligationStore`, recovery, several evaluators|3
|5|timers in the pipeline; absence, hold and window stages|2
|6|later: state store for rules (8.5); event time; sequences|5

For deliveries, steps 1 to 4 are enough: **the use case needs no change of the pipeline.** Step 5 is independent of 3
and 4.

**Event time (later).** The time comes from a field of the record. A watermark for each source partition says "no older
events are expected"; a silent partition is left out after a time. Late events are counted, or give a *correction* of an
emitted window, with the same ID and a higher version. In a replay the clock follows the data, which section 4 allows.
This needs a limit for stored samples, and a user. **Sequences** ("A, then B, then C") build on it. Their form is open;
it will not be DPQL.

## 13. Tests
**Two tests that can disprove the approach:**
1. *Durable state* (section 6.5). Two or three programs use one database and are stopped or killed at each point between
   lock, commit, answer, sending and marking, with a lost answer followed by a change of another program. They plan
   overlapping days at the same time, with different plan versions, and start one after the other with a slow source. At
   the end, each occurrence has the state that the arrivals imply, no day is missing, and the first delivery of each
   event is in order.
2. *Timers in the queue thread* (section 7). A simple reference evaluates a complete list of records in the order of
   their admission. Random lists for several keys, with a manual clock and stages that are blocked at chosen points,
   must give the same events. If this needs a sleep, or a lock in every stage, timers need a service of their own.

**Others:** all time zone changes of ten years and skipped days; all rows of the tables in this document, with values at
each limit and one microsecond beside it; all orders of three arrivals and a changed deadline; the end of a run while a
timer runs; unchanged speed without timers; all execution modes; sandboxed submitters. No test sleeps.

## 14. Out of scope
- **Escalation:** who is told, by which way, reminders, acknowledgement, texts. The application gets events with an ID,
  times and its own `data`.
- Starting jobs at a time: this is not a scheduler. Service level reports: the stored occurrences are a source for them.
- Partial deliveries ("3 of 5 files" can be five obligations), and working hours ("within 4 working hours").

## 15. Alternatives
|!Alternative|!Why not
|`FOR 5 MINUTES` in DPQL|DPQL conditions are also sent to databases and services, which cannot do this; parser, editor and completion would need a second model
|a timer thread for each stage|needs a lock in each stage, and records and timers in no defined order
|one timer thread that submits "tick" records|every other stage would have to know and pass on such records
|obligations as a stage|an obligation exists without a record, and longer than a run
|a leader for the evaluators|not needed with a lock for each obligation; it would add an outage at each takeover
|checkpoints of `AbstractWatchDataProviderBase` as the store|one value for each provider; no search by due time

## 16. Questions
Also decided: PostgreSQL is the first database (6.5).

|!#|!Question|!Recommendation
|1|Order: obligations (steps 1 to 4) before the stages (step 5)?|yes, as deliveries need only these
|2|A local time that exists twice: first or second as default?|the first; a warning an hour early is better than one an hour late, and the event shows that the time was ambiguous
|3|Does a file without a named day ever fill an older gap?|decided: no; its time decides (6.3), and the application names the day if it knows better
|4|Lists of national holidays with Qore?|no; iCalendar files later
|5|Separate modules `WorkCalendar`, `Obligations`, `ObligationsSql`, `EventRules`?|yes; only `ObligationsSql` needs `SqlUtil`
|6|Does a source that is behind delay a warning?|only after downtime, for at most 5 minutes; otherwise warn in time and say what is not known

## 17. Not checked
- Nothing of the pipeline part was built. The trials were small Qore scripts for local times (section 5) and for the
  order of timers and readings (section 8.2), and the code in sections 1 and 8 was run against empty classes.
- The store: locking of the plan row and repeated operations were not tried on any database. A lost connection can keep
  its transaction open until the server notices; repeated operations then wait.
- The cost of a time for each record, and of waits with a time limit.
- The documentation of the other systems was read; the systems were not tried.
