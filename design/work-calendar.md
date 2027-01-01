# WorkCalendar 1.0

A civil day is a Gregorian label such as `2027-01-04`. The time zone matters when
mapping an instant to a day or resolving a local time. No query reads the system clock.
For the next working day from an instant, take `localDay(instant)`, call
`addWorkingDays(day, 1)`, then call `resolve(next, "06:00:00")`. See the example in
[WorkCalendar.qm](../qlib/WorkCalendar.qm). Schedules and durable obligations remain
[in the draft](../design-pending/event-rules.md).

## Date arithmetic

Validate each label before use. Store the caller's holiday names and index extra days and
weekend numbers for lookup. A skipped day takes precedence over every other rule. An
extra day opens even a named holiday. A holiday takes precedence over the weekend.
A calendar and its copies share no mutable working state.

Use midnight UTC as an arithmetic coordinate for each label. Advancing by 86400 seconds
on this coordinate advances one label even when a local day lasts 23 or 25 hours.
A successful round trip of local noon proves a day exists. Otherwise find the earliest
valid time at or after local midnight and check its day. Counting excludes the start,
returns it unchanged for zero, and stops with an error at the 36600-day search boundary.
Each loop iteration is a Qore cancellation point. Monthly ordinals need at most 31 probes.

## Wall time

Use the requested fields as UTC coordinates to get a number W. For each distinct nearby
offset O in seconds east of UTC, the only possible matching instant is W minus O.
Check that the region actually has offset O at that instant. The earlier of two matches
wins and the result reports the ambiguity. If a forward transition skips W, binary search
for its first second with the new offset. Return that instant with the moved flag, or
raise an error if it falls on a different civil day. This treats midnight gaps, half-hour
changes and entire missing days consistently.

The public TimeZone API has no transition iterator. The search assumes IANA offsets
within one day and no two changes in a six-hour probe interval. The local TZif check
before choosing the interval found a largest absolute offset of 57368 seconds and
a smallest transition spacing of 344400 seconds across 486 regions. Those observations
do not constrain future zone databases or arbitrary custom rules. The regression fixtures
use historical instants in Prague, Dublin, Lord Howe, São Paulo and Apia.
