# A CPU and Wait Profiler for Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Accepted on 2026-12-25 for Qore 3.1; not implemented. A throwaway trial of section 4 was built and measured.
Section 11 has the decisions.

**Reviews:** two independent reviews each of drafts 1, 2 and 3, all "agree with changes"; both reviewers agree with
draft 4.

**Target:** Qore 3.1, without the memory profile (section 6).

## 1. Summary

A user should be able to ask "where does my program spend its time?" and get an answer in terms of Qore functions, files
and lines, without changing the program, and also on a system in production:

```
qore --profile=out.pb.gz program.qr
```

The proposal is a **sampling** profiler in libqore: it looks at the call stacks that Qore already keeps, some hundred
times a second.

|!Profile|!Answers|!How
|CPU|which code uses processor time|a timer of the CPU time of each thread marks the frame that runs; the thread records its own stack at its next return from a call
|wait|where threads wait: locks, I/O, databases, sleep|a sampler thread reads the stacks of the waiting threads

When no profile runs, a call does nothing that it does not do today. The result is a file in the `pprof` format, for which
viewers exist, or text.

## 2. What exists

|!Area|!Today
|Call stacks|every call in every execution mode puts a frame on a list of its thread, and another thread can read it (`design/call-stack-publication.md`)
|Return from a call|removes the frame in one function, `publish_popped_stack_location()`, which then checks a flag of the thread: "is somebody reading my stack?"
|`get_all_thread_call_stacks()`|gives the stacks of all threads to Qore code
|Generated code|keeps the frame pointer chain, but gives no symbols to Linux `perf`
|Thread CPU time|read for the CPU limit of a sandbox, on Linux and macOS
|`tools/perf`|tools for the developers of Qore, not for users
|Issues|none for a profiler

## 3. Reading stacks from another thread is not enough

The obvious design is a sampler that calls `get_all_thread_call_stacks()` 1000 times a second. With functions that run
long, it is right: two functions with 75% and 25% of the work were shown as 75/25 (AST, IR) and 73/23 (JIT).

With short functions it is wrong. A loop calls `leaf()`:

|!Mode|!Time of one call|!True share of `leaf()`|!Shown
|IR|1.9 us|at least 70%|46%
|JIT|1.2 us|at least 81%|**19%**
|JIT|0.34 us|at least 30%|0.5%

The true share is the time of the loop in `leaf()`, from runs with an empty loop; the time of the call itself comes on top.

The reason is in the design of the call stacks. To keep calls cheap, the reader forces a memory barrier on all threads,
and a thread that returns from a call during that time waits. So the reader nearly always finds a thread *just after a
return*, and the function that returned is gone. This is known from other languages as safepoint bias. It sends users to
the wrong function, and it is worst for the fastest code.

A thread that *waits* does not change its stack, and the method is right for it.

## 4. CPU profile

### 4.1 Mark and record

1. Each thread has a timer that runs only while the thread uses the processor. The kernel interrupts the thread itself.
2. The signal handler **marks**: it stores the address of the current frame in a small buffer and sets a bit in the flag
   that each return checks. It does nothing else.
3. At its next return from a call, the thread sees the bit and **records** its own stack, starting at the marked frame,
   in normal code.

This gives the stack at the time of the signal, not at the time of the return. Every change that takes a frame off the
list checks the flag, also the few places that take one off for a moment and put it back; both reviewers looked for
another way and found none. So since the mark no frame was removed, except the one that is being removed now, whose memory
is still there. The marked frame is that one, or it is still on the list. Calls that were made in between are on top of
it and are left out.

**Why not record in the handler** (draft 1): the interrupted thread can be anywhere, such as in `malloc()` or in the
construction of a frame of a binary module, so the handler could not safely ask a frame for its name. Now all this happens
in normal code, and names are copied while their Program is still in use.

### 4.2 Trial

I built this into libqore (about 190 lines, Release, Linux x86-64) and ran it with 1000 samples per second of CPU time:

|!Case|!Expected|!AST|!IR|!JIT
|two functions, 75% / 25%|75 / 25|75.1 / 24.8|75.0 / 24.9|76.7 / 22.0
|`leaf()`, 1.2 us in JIT code|JIT: at least 81%|99.5%|99.9%|**82.1%**
|a long loop in the caller, then a short call|nearly all in the caller|100%|99.9%|99.9%
|a function that only returns `x + 1`|not known|39.8%|0%|25.6%

- About 0.1% of the samples were lost. The trial does not yet count marks of the same frame together (section 4.3).
- 1312 threads that started and ended, with exceptions through 200 frames, Programs that were created and deleted, and
  child processes that started after the threads had ended: no error.
- 10000 samples per second in 4 busy threads, while another thread read all stacks 440000 times: no error, 5% lost.
- valgrind memcheck, a shorter run: no error.
- Python code on the stack, called from Qore and calling Qore: no error. Time in Python is counted for
  `PythonProgram::callFunction`.
- Speed at 0, 100 and 1000 samples per second: no difference that could be told from the noise, which was large (up to
  40%, as the host had other load). It needs a measurement on a quiet host.

### 4.3 Rules

**The handler**

- It only loads and stores to memory that was allocated before, with atomic types that are checked at compile time to need
  no lock. It uses no thread-local variable.
- *Whose signal is it?* The signal carries a number: a place in a fixed table and the number of the profile. The handler
  compares it with the table before it uses anything else, and ignores a signal of an old profile. The table is never
  freed. (The trial has a plain pointer there, which is not enough.)
- Marks of the same frame that follow each other are counted together, so a loop without calls needs one place in the
  buffer.

**The flag** becomes a set of bits, as a reader of the stack uses it too. It is still one load for a return, and the order
of store and load stays as it is.

**Recording**

- It uses memory of a fixed size and raises no exception, as it can run in a destructor. If the memory is full or a stack
  is deeper than 128 frames, this is counted.
- Marks that arrive while it runs are kept for the next return.
- *Frames of binary modules* (`jni`, `python`) can be incomplete, not only when they are removed but also while Qore code
  that their constructor or destructor calls is running. So they are always shown as `<external>`, in both profiles, and
  none of their methods is called.

**Start**

- The profiler sets another bit, and each thread throws away old marks, unblocks the signal and makes its timer at its next
  return. So nothing changes in a process that is not profiled: no signal mask, no handler.
- A thread that is in a loop without calls then has no timer. For this case the start also notes, for each thread, the
  current frame and the CPU time. As long as the thread has not returned from anything, the CPU time since then was used in
  that frame or in what it called. The profile shows it so, marked as "not sampled". If there is no reliable start value,
  the time is shown as not assigned. With `qore --profile` this does not occur, as each thread has its timer from its
  start.

**Stop**

- The profile becomes invalid first, so that no new signal is accepted. Then the code that stops it reads each thread as any
  reader of a stack does today: it takes the lock of the stack, sets the bit for a reader and forces the memory barrier.
- A thread also takes this lock when it records its own marks. So a thread that returns has either finished recording, or
  it waits for the lock and the removed frame still exists. The marks that are left are valid while the lock is held, and
  are recorded for the thread, also if it is in a long loop.
- A handler that was already running can still write a mark after this. Each mark has the number of its profile, so such a
  mark is counted as late and thrown away. The thread's place in the table is given to a new profile only when the thread
  has confirmed, at a return, that it is done with the old one.
- Locks are taken in the order that exists: first the thread list, then the stack of a thread. A thread takes no other lock
  while it records. The thread that stops the profile reads its own stack without the lock.
- Making a timer and the end of a thread use the same locks, so that neither can overlap with a stop.
- The same code deletes the timers. Each thread sets its signal mask back at its next return.
- The thread list lock is held meanwhile, so that no thread can end.

**End of a thread:** it blocks the signal, deletes its timer, hands over its data and then leaves the thread list. The mask
is only changed if this runs in the thread itself.

**`fork()`:** timers are not inherited. The child clears its marks and has no profile.

**Lost samples** are counted by reason: buffer full, no frame, stack too deep, late. A profile in which more than 5% are
lost, or a thread with much CPU time was not sampled, says so at the top of the text report.

**Stack overflow:** Qore threads have no alternative signal stack today. The handler itself needs little, but the kernel
stores the registers on the stack, up to some KiB. This must fit into the reserve that Qore keeps for the end of a stack;
otherwise the threads need an alternative stack while a profile runs.

**The signal.** No signal is free in every process: V8 uses `SIGPROF` for its own profiler, Java `SIGUSR2`, Qore
`SIGRTMIN+1`, other libraries low real-time signals. Proposed is a high real-time signal (`SIGRTMAX-3`) with an option to
choose another. The profiler refuses to start if the signal has a handler already or signal handling is off (`-b`).

**The current line.** A frame gives the line of its call. The line that runs in the innermost function is in another
variable, which is not changed at the same moment as the frame. The first version gives the function and its first line for
the innermost frame. The exact line can be added when a test shows that it is always the right one.

### 4.4 What is not seen

- A call that is made without a frame, as some calls in AOT and IR code, is counted for its caller. This can be the
  explanation for the 0% in the last case of section 4.2.
- Time in the library, such as in a regular expression, is counted for the builtin function.
- Time in foreign code is counted for the builtin function that called it.
- Threads of other libraries that never run Qore code are not seen.

### 4.5 Platforms

|!Platform|!Method
|Linux|as above
|FreeBSD|its timers do not support the CPU time of a thread, so another source for the signal is needed; not in the first version
|macOS|no such timers either. A sampler thread can send the signal to each thread that used CPU time since the last sample, and the rest is the same. Not tried

On a platform without support, the CPU profile raises an exception, rather than giving a wrong result.

## 5. Wait profile

A sampler thread in libqore looks at each thread at an interval and compares its CPU time with the time that has passed.
The difference is the time that the thread did not run: it waited, or it wanted to run and got no processor. The stack at
that moment gets this time.

The result is an **estimate**, and the profile says so. It is good for the usual question, a thread that waits long for a
lock or a database. For a thread that changes quickly between work and waiting, the waiting can be shown at the wrong
place. The first look at a thread only gives the start values and counts nothing. The profile gives the interval, and the
time for which a thread was not looked at.

- *Locks.* Reading needs the lock of the thread list, and threads cannot start or end meanwhile. The sampler reads a few
  threads for each lock, with one memory barrier for all of them, and at most 128 frames of each.
- *Cost.* `get_all_thread_call_stacks()` takes 250 us for 50 threads with 10 frames and 1 ms for 200. The sampler does not
  make Qore values, so it should need less. It takes threads in turn and lowers its rate if it uses more than 1% of a
  processor.
- *Fairness.* The interval is changed at random by up to half, so that it does not run in step with the program.

## 6. Memory profile: later

Draft 1 had a memory profile ("what allocated the memory that is in use"). Both reviewers advise to leave it out of 3.1,
and I agree. It is as much work as the rest together, and the idea of draft 1, to share the field that records the memory
limit of a sandbox, does not work: a sandbox with a limit uses that field already. It needs its own records, which must
remain valid when memory is freed by another thread or after the profile, and objects, dates and numbers are not covered
by the places that exist. It should get a design of its own, with a trial like that of section 4.

## 7. Interfaces

- **Command line:** `qore --profile=<file>`, with `--profile-type=cpu|wait` and `--profile-rate` (default 100 per second,
  at most 1000). A program compiled with `qcc` reads `QORE_PROFILE`, but not if it runs with the rights of another user
  (setuid).
- **Module `Profiler`:**

  ```qore
  %requires Profiler

  Profiler::start(<ProfileOptions>{"type": PT_CPU});
  work();
  Profiler::stop().write("out.pb.gz");
  ```

- **Text report:** the time of each function itself, and with the functions that it calls.
- **HTTP** (after the first version): a handler for `HttpServer` that returns a profile of the next seconds, for a server
  that cannot be restarted. It needs an authenticator *and* a permission check that the application gives, allows one
  request at a time (otherwise status 409), at most 300 seconds, and stops the profile if the client goes away.

One profile of each type can run at a time, and only the code that started it can stop it.

**Formats:** `pprof` (compressed protobuf) and collapsed stacks (one line for each stack, for flame graph tools). libqore
writes `pprof` itself, as the few record types need no protobuf library. The OpenTelemetry signal for profiles is still in
development; it can be added when it is stable.

## 8. Restricted code

A profile shows names, files and the structure of all code in the process.

- Only unrestricted code can start, stop or read a profile. The check is made again when a profile object is read or
  written, as such an object can be given to other code.
- Code in a sandbox is profiled like other code. The profile gives the ID of its Program. This does not always tell which
  tenant it belongs to.
- A profile holds no values of variables, arguments or SQL.
- Names and file names come from the code, also from restricted code, so they are limited in length and escaped in text
  output.
- A file is created with mode 0600 and not through a symbolic link; the file system rules of the calling code apply.

## 9. Costs

|!State|!Target
|no profile|no added instruction in a call or return; no change in the benchmarks
|CPU, 100 per second|under 1%, with 200 threads and with 50 frames
|wait|under 1% of one processor, by the limit in section 5

These are targets; section 4.2 has what is measured.

## 10. Phases and tests

|!Phase|!Content|!Done when
|1|CPU profile on Linux, command line, module, `pprof` and text|the cases of section 4.2 pass as tests in all modes and in compiled programs; costs measured on a quiet host; a real profile opens in `pprof`
|2|wait profile|waits that are longer than ten intervals are shown within 10%; the delay of threads that start, end or return meanwhile is measured
|3|macOS; HTTP|the same tests pass there; a server under load can be profiled
|later|memory profile, FreeBSD, exact line|own designs or trials

**Tests:** known shares in all execution modes and in compiled programs; signals forced at each step of a call, a return,
the recording, an exception, the start and end of a thread; one loop without calls that runs from before the start until
after the stop; a late signal of an old profile; a stop while threads end; failed allocations; a signal near the end of
the stack; Programs deleted during a profile; `fork()`; frames of `jni`, `python` and
`JavaScript`; full buffers; start and stop many times; a signal that is already used; restricted code; valgrind and
ThreadSanitizer; ARM.

**Alternatives:**

- *A counter in each function* (as Python's `cProfile`): exact numbers of calls, but it slows down short calls most, which
  falsifies the result, and needs different compiled code.
- *No signal; another thread marks the frame:* the thread can return before it sees the mark, and the memory of the frame
  is then used by another call. This would again lose the short functions.
- *Symbols for Linux `perf`:* useful for the developers of Qore, and can be added separately. It needs rights that users
  often do not have (it was refused on the test host) and does not show AST and IR code.
- *Reading the process from outside*, as Python 3.15 does: needs rights to the other process, and a reader that knows the
  layout of the C++ objects of each version.

## 11. Decisions

All were accepted as proposed on 2026-12-25.

|!#|!Question|!Decision
|1|CPU profile by mark and record (section 4)?|yes
|2|What belongs to 3.1?|phases 1 and 2; phase 3 if time allows
|3|Memory profile?|not in 3.1; own design later
|4|Names: module `Profiler`, option `--profile`?|yes

## 12. Not checked

- Programs compiled with `qcc`, frames of `jni` and `JavaScript`, ThreadSanitizer.
- ARM, macOS, FreeBSD, musl. All measurements are from one Linux x86-64 host with other load.
- Most rules of section 4.3 are not in the trial: start and stop in a running process, the table and profile numbers,
  recording by the code that stops the profile, counting marks together, memory of a fixed size, external frames deeper in
  the stack, `fork()` (its child processes start another program), the choice of the signal.
- The cost without a profile was not compared with an unchanged build.
- The trial used the installed `python` module, which was built with an earlier version of Qore.
- The wait profile.
