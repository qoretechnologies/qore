# A Memory Profiler for Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Accepted on 2026-12-26; not implemented. A throwaway trial was run. Section 9 has the decisions.

**Target:** phase 1 in Qore 3.1 (qore#10166), marked as experimental, if the CPU and wait profiles are done in time.

**Reviews:** two independent reviews each of drafts 1 and 2; draft 3 has the last changes that they asked for.

**Companion:** `profiler.md` (CPU and wait profiler, qore#10121), whose module, options and file format are used here.

## 1. Summary

A user should be able to ask "what uses the memory of my program?" and "what grows?" and get an answer in Qore
functions:

```
qore --profile=mem.pb.gz --profile-type=memory program.qr
```

A small library that is loaded **only when the option is given** stands between the program and `malloc()`. It picks one
allocation in every 512 KiB on average, and records its size and the Qore call stack. When a recorded block is freed,
the record is removed. What is left is the memory in use.

Nothing changes in the code of Qore that allocates and frees memory, and a program that is not profiled pays nothing.

## 2. Why not inside libqore

The first idea (draft 1 of `profiler.md`) was to record at the places where Qore tells the memory limit of a sandbox
about strings, lists, hashes and binaries. This has problems that the new method does not have:

|!Question|!Inside libqore|!Between program and `malloc()`
|cost when not used|a check at each place|none, as the library is not loaded
|what is seen|strings, lists, hashes, binaries|also objects, dates, numbers, parsed code, and memory of C and C++ libraries
|memory freed by another thread|needs records that outlive their thread|one table by address
|field for the record|needed in each value; the sandbox uses the only one|not needed
|start in a running process|possible|only if the process was started with the option

## 3. Trial

About 100 lines, loaded into the installed Qore 3.0.0 (Release, Linux x86-64) with `LD_PRELOAD`.

**Known memory.** A program holds 40 strings of 1 MB, a list with 2 million integers, 30000 objects, a hash with 100000
keys, and 20 binaries that one thread makes and another keeps, while it also allocates and frees all the time:

|!Function|!Expected|!Shown
|`strmul` called by `hold_strings`|40 MB|45.0 MB (38 samples)
|`hold_list`|16 MB or more (2 million values of 8 bytes)|17.1 MB (1 sample)
|`binary` called by `other_thread`|10 MB|9.8 MB (12 samples)
|`hold_objects`, `Node::constructor`|not measured|39.8 MB (76 samples)
|all|143.9 MB (from `mallinfo2()`)|136.0 MB

5.7 GB were allocated in this time.

**Leak.** In a program with a function that adds to a cache for ever and one that does not, the first had 65 MB after
0.7 s and 171 MB after 1.7 s; the second did not appear.

**Stress.** 5.4 million samples (one in every 4 KiB) with 496 threads, exceptions through 200 frames, Programs that were
created and deleted, and child processes: no error. A program with the `python` module: no error.

**Speed.** A loop that only makes strings, lists and hashes: 1910 against 1987 units of work (means of 4 runs), 4%
slower, with a library that was not optimized. This is one thread on a host with other load; it says nothing about many
threads that allocate.

## 4. How it works

- **Picking.** Each thread counts down the bytes that it allocates. The distance to the next sample is random with a
  mean of 512 KiB, so that a program with a regular pattern is not shown wrongly. A sample of size *s* counts for *s /
  (1 - exp(-s / 512 KiB))* bytes, which makes the sum right on average. Go does the same with the same mean.
- **Freeing.** Every `free()` must know if the block was recorded. A table of small counters, by a hash of the address,
  says "no" for nearly all blocks with one load. Only otherwise is the table of records searched, under a lock. The
  table is divided into parts with a lock each, a search is limited, and samples that do not fit are counted as lost.
- **`realloc()`** takes the old record out before the call, as another thread can get the old address at once when the
  block moves, and puts it back if the call fails, as the old block is then still in use. A size of 0 can release the
  block and is handled apart. Errors, `errno` and the checks of alignment stay those of the system's `malloc()`.
- **No allocation inside.** The library uses its own memory, and a mark for the thread prevents that it records itself.
  A report first copies the records and writes the text after it has released the locks.
- **`fork()`:** in the child, the library is switched off first and does not use its locks again. It does not hold its
  locks during `fork()`, as code of other libraries that runs then can allocate memory and would wait for ever.
- **What is not Qore.** Memory that is allocated without a Qore frame, such as by threads of a library or while a
  program is loaded, is shown as `<no Qore code>`.

**The stack.** The sample is taken in the thread that allocates, and the list of frames is valid for its own thread at
any time. But `malloc()` can be called from anywhere, also from code that is just making a frame or its name. So libqore
needs a new internal function "copy the names of my frames to this buffer" with strict rules:

- It does not allocate, take a lock or raise an exception. It must not use the function that gives the name of a frame,
  as this one makes the name at its first use. It copies the parts of the name (class and function), which exist
  already.
- Frames of binary modules are shown as `<external>`, without a call to any of their methods, as in `profiler.md`.
- It gives a stack only between the end of the thread's registration and the start of its removal. For all other times,
  and for threads that Qore does not know, it gives none.

The trial did not have these rules: it used the name function, and addresses inside the installed library.

## 5. What the user gets

- **In use:** at the end of the program, at a time that it chooses, or on a request.
- **Allocated:** the sum since the start, which shows where a program works the memory hard, even if it frees it.
- **Difference** of two profiles: `pprof` can make it from two files (`-diff_base`). This is the answer for a leak.
- **Not explained:** the text report gives the memory in use according to `malloc()`, and the resident size of the
  process. The difference is unused memory that `malloc()` keeps, code, stacks, and memory that does not come from
  `malloc()`.

At the end of a program most memory is freed. So the profile is made when the main program has ended and before its data
is released.

**Module:** `Profiler::snapshot()` returns the profile of the memory in use. If the process was not started with the
option, it raises an exception that says so. To have it ready on a server without cost for sampling, the process can be
started with `--profile-type=memory --profile-rate=0`; then `Profiler::start()` begins to sample. Memory that was
allocated before that is not known, and the profile says so.

## 6. Loading the library

`qore --profile-type=memory` starts itself again with the library, by its full path from the installation, in the
environment variable of the dynamic loader. This is done once, before anything else, and a mark prevents a second time.
The library then takes only its own entry out of the variable, so that child processes do not get it and other libraries
that the user has there stay. If the library is not active after the start, Qore ends with an error.

- *Linux with glibc, FreeBSD:* `LD_PRELOAD`.
- *Alpine (musl):* `LD_PRELOAD` works there too, but Qore changes the allocator on musl; to be tried.
- *macOS:* `DYLD_INSERT_LIBRARIES`. The system ignores it for protected programs; to be tried.
- *Programs compiled with `qcc`:* started by `qore --profile-exec <program>`, which does the same.
- *Programs with other rights* (setuid): the loader ignores the variable, and the profile does not start.
- *Builds with jemalloc:* the library must call the next `malloc()` in the order of loading, not that of glibc as in the
  trial.

## 7. Limits

- It does not say **who holds** the memory, only who allocated it. For a leak through a cache, this is often the same
  place, but not always. A list of the objects in use and what refers to them needs a walk through all values, with all
  threads stopped. This is a separate question.
- Libraries with their own allocator are not seen: Java, V8, Arrow with mimalloc, `mmap()` by other code.
- Small amounts are not exact: with one sample in 512 KiB, a function that has 5 MB in many small blocks gets about 10
  samples, an error of about 30%. Large single blocks are nearly exact. `--profile-rate` can make it finer.
- Memory is counted for the function that allocated it last. When a list grows, the new block belongs to the code that
  made it grow.

The rules for restricted code are those of `profiler.md`: only unrestricted code can start or read a profile, and it
holds no values.

## 8. Phases and tests

|!Phase|!Content|!Done when
|1|library, command line, `pprof` and text, on Linux with glibc|the cases of section 3 pass as tests; on a quiet host 5% or less in the loop of section 3, also with as many such threads as processors; the memory of the library itself is measured
|2|module functions, start with rate 0, `qcc` programs|a server can give two profiles and their difference
|3|macOS, Alpine, FreeBSD|the same tests pass there

Phase 1 needs the writer for `pprof` from phase 1 of `profiler.md`.

**Tests:** known memory by function; memory freed by another thread; `realloc()` that moves and that does not;
`memalign()` and its relatives; `realloc()` that fails; `fork()` while other threads allocate; allocation while a thread
starts and ends, and while the name of a frame is made; nearly full and full tables; other libraries in `LD_PRELOAD`;
all execution modes; frames of `jni` and `python`; allocation while a frame is made or removed; valgrind cannot be used
with it, so AddressSanitizer on the library's own code.

## 9. Decisions

|!#|!Question|!Decision
|1|A library between program and `malloc()`, not code in libqore?|yes
|2|When?|phase 1 in 3.1, marked as experimental, if the CPU and wait profiles are done in time; phase 2 when phase 1 has met its limits
|3|"Who holds the memory"?|not now

## 10. Not checked

- All platforms but Linux x86-64 with glibc; builds with jemalloc; `qcc` programs; `jni`.
- The rules for the stack, `fork()` and `realloc()` in section 4, which the trial does not have.
- The speed on a quiet host, with many threads that allocate, and with programs that hold very many recorded blocks.
- That a program restarted this way behaves the same: its process ID stays, but the environment is read twice.
