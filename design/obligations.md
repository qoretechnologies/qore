# Monitoring expected arrivals

The Obligations module covers the in-memory part of #10457. Applications supply one clock and one store per monitor.
They register a finite schedule, feed delivery reports, and consume events. They can call evaluate() directly at each
deadline. The optional worker calls the same store operation. The application owns the planning horizon and must
register later occurrences before an unnamed report can be assigned to them.

## Ordering

Each store operation takes effect under one mutex. The clock reading passed into the operation records when the
monitor received the request. Ordering follows the store, including when two requests have equal timestamps.
A named report selects its occurrence even outside the interval. Otherwise the latest opening at or before delivery
wins. Register all relevant openings first, or name the occurrence. A report that has no match waits for the first
plan that can claim it. Only a new or moved opening can make such a report eligible, so the store can restrict its
search to pending reports of that obligation. A change never reassigns a matched report.

|!Situation|!Effect
|Delivery exactly at the deadline|On time.
|Report received before expect()|Queue the report once by obligation and arrival ID.
|Evaluation at the warning time|Raise overdue once if the occurrence is still open and unreported.
|Report received after overdue|An on-time delivery corrects the warning. A late one closes it with a late event.
|Two deliveries|The earlier timestamp wins. Equal times use the smaller ID. A later losing report is unmatched.
|Revised deadline|A newer version can withdraw an outstanding warning if the warning time moves into the future.
|Cancelled occurrence|A later report is unmatched. A closed occurrence stays closed.

The calendar source uses nominal local days as occurrence names. It resolves a local time with WorkCalendar before
adding or subtracting elapsed microseconds. A one-day lead is always 86400 seconds across a clock change.

## Limits and failure

The memory store keeps a copy-on-write snapshot during a mutation. On error it restores the prior state including
event IDs, counters and receipt history. Evaluating a large set of deadlines fills the available event slots in
registration order. Drain events and evaluate again until the next deadline is absent or in the future. At capacity
a further due warning raises OBLIGATION-LIMIT. A plan update and its resulting events must fit as a unit.

Closed rows and processed receipt IDs have independent FIFO retention limits. Neither eviction removes unread events.
A caller that wants long-lived deduplication must use new identities after expiry. Event IDs are JSON tuples with
scope, obligation, nominal occurrence, version and revision. Unmatched reports use scope, obligation and receipt ID.
An earlier report that leaves the status unchanged emits the same status with a new revision and closes the
displaced winner's event. Reading consumes the events. Process exit loses all state. Persistent storage, recovery and
delivery acknowledgments
remain separate work.

## Worker lifetime

The worker holds the clock and store. It has no reference to the monitor. The monitor owns the thread ID and joins
on stop or destruction. A failed start joins and clears the worker before propagating the error. A separate
mutex protects publication of the worker to callers that wake it. A generation counter closes the gap between checking
the store and entering a wait.
A full queue waits for consumption. An idle worker waits for a schedule change. With a future deadline the worker
sleeps at most 60 elapsed seconds before checking wall time again. Every exit unregisters the clock waiter, including
cancellation. No observer runs under the store mutex. Consumers handle the returned events in their own code.
