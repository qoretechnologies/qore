# -*- mode: qore; indent-tabs-mode: nil -*-
#! Clocks for deadline processing

/* Clock.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {

#! Wall time and elapsed time for deadline processing
public class AbstractClock {
    #! Returns an absolute instant for civil deadlines
    abstract date now();

    #! Returns elapsed microseconds from an unspecified origin
    abstract int monotonicUs();

    #! Waits on a caller's condition until signalled or the elapsed deadline is reached
    /** Hold @a lock when calling. The wait releases and reacquires it. The deadline is in
        monotonicUs() units, or NOTHING for an indefinite wait. A wait can return early.
        Always recheck the caller's predicate under the lock. Cancellation interrupts the wait.
        Call finishWaiter() on worker exit, including exceptional exit.
    */
    abstract waitUntil(Condition cond, Mutex lock, *int due_us);

    #! Reports that this thread will no longer wait on the clock
    finishWaiter() {
    }
}

#! A clock using the host wall and monotonic clocks
public final class SystemClock inherits AbstractClock {
    date now() {
        return now_us();
    }

    int monotonicUs() {
        return clock_get_monotonic_us();
    }

    waitUntil(Condition cond, Mutex lock, *int due_us) {
        if (due_us === NOTHING) {
            cond.wait(lock);
            return;
        }
        int current = monotonicUs();
        if (due_us > current) {
            # Zero means no timeout. Round up without adding to a possibly maximal deadline.
            cond.wait(lock, 1 + (due_us - current - 1) / 1000);
        }
    }
}

#! @cond nodoc
# Object identity distinguishes successive registrations by the same worker.
class ClockWaiter {
    public {
        string tid;
        Condition cond;
        Mutex lock;
        *int due;
        bool waiting = True;
    }

    constructor(Condition c, Mutex m, *int d) {
        tid = gettid().toString();
        cond = c;
        lock = m;
        due = d;
    }
}
#! @endcond

#! A clock for tests that advances only when directed by the test
/** Start workers with an on_exit call to finishWaiter(). Use a barrier before advancing so the
    workers have registered their first waits. Drive this clock from one thread outside the
    workers' locks. Each advance visits deadlines in order and lets the workers due at each
    instant register their next waits or finish before moving on.
*/
public final class ManualClock inherits AbstractClock {
    private:internal {
        Mutex guard();
        Condition changed();
        hash<string, ClockWaiter> workers;
        date wall;
        int elapsed = 0;
        int limit_ms;
        bool advancing = False;
    }

    #! Start at an absolute instant with zero elapsed time
    /** @param start initial wall time as an absolute date
        @param waiter_timeout_ms maximum real milliseconds to wait for each group of due workers
        @throw CLOCK-ERROR invalid start or timeout
    */
    constructor(date start, int waiter_timeout_ms = 10000) {
        if (start.relative() || waiter_timeout_ms < 1 || waiter_timeout_ms > 2147483647) {
            throw "CLOCK-ERROR", "expected an absolute start and a positive 32-bit waiter timeout";
        }
        wall = start;
        limit_ms = waiter_timeout_ms;
    }

    #! A clock and its wait registrations have a single identity
    private:internal copy() {
    }

    date now() {
        AutoLock al(guard);
        return wall;
    }

    int monotonicUs() {
        AutoLock al(guard);
        return elapsed;
    }

    waitUntil(Condition cond, Mutex lock, *int due_us) {
        ClockWaiter w(cond, lock, due_us);
        {
            AutoLock al(guard);
            changed.broadcast();
            if (due_us !== NOTHING && due_us <= elapsed) {
                remove workers{w.tid};
                return;
            }
            workers{w.tid} = w;
        }
        on_exit defer_thread_cancel(sub () {
            AutoLock al(guard);
            w.waiting = False;
        });
        cond.wait(lock);
    }

    finishWaiter() {
        defer_thread_cancel(sub () {
            AutoLock al(guard);
            remove workers{gettid().toString()};
            changed.broadcast();
        });
    }

    #! Sets both readings and wakes due workers without waiting for them to finish
    /** Wall time may move backwards. Use this method when a worker is deliberately blocked.
        @throw CLOCK-ERROR relative wall time, decreasing elapsed time or concurrent advance
    */
    setTime(date instant, int elapsed_us) {
        if (instant.relative()) {
            throw "CLOCK-ERROR", "expected an absolute wall time";
        }
        drive(instant, elapsed_us);
    }

    #! Advances both readings by a fixed duration, including intermediate deadlines
    /** Use fixed units up to days. A day means 86400 seconds.
        @throw CLOCK-ERROR invalid duration, overflow or concurrent advance
        @throw CLOCK-WAITER-TIMEOUT a worker did not register another wait or finish in time.
        The clock remains at the reached deadline.
    */
    advance(date delta) {
        if (!delta.relative() || delta.years() || delta.months() || delta.durationSeconds() < 0
                || delta.durationSeconds() > 9223372036854 || delta.durationMicroseconds() < 0) {
            throw "CLOCK-ERROR", "expected a nonnegative fixed duration";
        }
        drive(NOTHING, delta.durationMicroseconds());
    }

    private int remaining(int end, string tid) {
        int left = end - clock_get_monotonic_us();
        if (left <= 0) {
            throw "CLOCK-WAITER-TIMEOUT", sprintf("waiter thread %s did not re-register or finish within %d ms",
                tid, limit_ms);
        }
        return 1 + (left - 1) / 1000;
    }

    private drive(*date instant, int value) {
        int target;
        {
            AutoLock al(guard);
            if (advancing) {
                throw "CLOCK-ERROR", "another clock advance is in progress";
            }
            if (instant === NOTHING) {
                if (value > 9223372036854775807 - elapsed) {
                    throw "CLOCK-ERROR", "elapsed time overflow";
                }
                target = elapsed + value;
            } else {
                if (value < elapsed) {
                    throw "CLOCK-ERROR", "elapsed time cannot decrease";
                }
                target = value;
            }
            advancing = True;
        }
        on_exit defer_thread_cancel(sub () {
            AutoLock al(guard);
            advancing = False;
        });
        while (True) {
            list<ClockWaiter> group = ();
            {
                AutoLock al(guard);
                int next = target;
                foreach ClockWaiter w in (workers.values()) {
                    # A shared condition can wake a later worker early. Keep its deadline
                    # until it re-registers or finishes, even while it checks its predicate.
                    if (w.due !== NOTHING && w.due <= next) {
                        int due = w.due < elapsed ? elapsed : w.due;
                        if (instant === NOTHING && due < next) {
                            next = due;
                            group = ();
                        }
                        group += w;
                    }
                }
                if (instant === NOTHING) {
                    int step = next - elapsed;
                    int us = wall.microseconds() + step % 1000000;
                    wall = wall.zone().date(wall.getEpochSeconds() + step / 1000000 + us / 1000000, us % 1000000);
                } else {
                    wall = instant;
                }
                elapsed = next;
            }
            int end = clock_get_monotonic_us() + limit_ms * 1000;
            # Never acquire a caller lock under guard. This pairs with registration under that
            # same caller lock, so a signal cannot pass between registration and Condition::wait().
            foreach ClockWaiter w in (group) {
                if (w.lock.lock(remaining(end, w.tid))) {
                    throw "CLOCK-WAITER-TIMEOUT", sprintf("waiter thread %s held its lock", w.tid);
                }
                on_exit w.lock.unlock();
                AutoLock al(guard);
                if (workers{w.tid} === w && w.waiting) {
                    w.cond.broadcast();
                }
            }
            if (instant !== NOTHING) {
                return;
            }
            AutoLock al(guard);
            foreach ClockWaiter w in (group) {
                while (workers{w.tid} === w) {
                    changed.wait(guard, remaining(end, w.tid));
                }
            }
            if (elapsed == target) {
                return;
            }
        }
    }
}
}
