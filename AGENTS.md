# Repository Guidelines

## Project Structure & Module Organization
- Start with [the contributor guide](DEVELOPING.md) and [design references by task](design/README.md).
- Check [design and packaging impact](DEVELOPING.md#check-design-and-packaging-impact) before submitting changes.
- `include/` and `lib/` contain the core C++ headers and implementation of the Qore runtime.
- `qlib/` holds standard Qore modules (`.qm`, `.qc`) shipped with the language.
- `modules/` contains optional/binary modules (built separately from the core).
- `examples/` provides sample programs; tests live under `examples/test/` as `*.qtest`.
- `docs/` and `doxygen/` hold documentation assets.

## Architecture Overview
- Before you say what Qore can or cannot do, or use an API that you have not checked, search the documentation: the MCP server `qore-docs` (`https://mcp.qore.org/mcp`, `search_docs`), or its sources in `doxygen/lang/`, `lib/*.qpp` and `qlib/`. Do not answer from memory. The server is public: send only general questions, never private code or details; check code with the local `qore`.
- The runtime, compiler, and core tooling are implemented in C++ with headers in `include/` and sources in `lib/`.
- Standard library modules are Qore sources in `qlib/`, loaded by the core at runtime.
- Optional integrations live in `modules/` (versioned separately).
- Parser/AST tooling lives in `modules/astparser/`; `qlib/Qdx.qm` and `doxygen/qdx` use it for docs.
- The `astparser` parser is a **tree-sitter grammar**: edit `modules/astparser/grammars/tree-sitter-qore/grammar.js`, then regenerate the committed `src/parser.c`/`src/grammar.json`/`src/node-types.json` with `npx tree-sitter-cli@0.26.13 generate` (version pinned in `package.json`; needs node, `nvm use v24`). CMake compiles the committed `parser.c` directly and never runs tree-sitter, so changes to language syntax accepted by the core parser (`lib/parser.ypp`, `lib/scanner.lpp`) must be reflected in `grammar.js` too, or `qdx`/docs builds will fail to parse them.
- The grammar's highlight query `modules/astparser/grammars/tree-sitter-qore/queries/highlights.scm` is compiled into astparser (`AstTree::getHighlights()`) and used by `qdx --post` to highlight Qore code in the HTML docs (`Qdx::QoreCodeFragmentHighlighter`); a grammar change that renames or removes node types, fields or tokens must update it, or the query fails to compile (`modules/astparser/test/highlights.qtest`). See `design/doc-code-highlighting.md`.

## Build, Test, and Development Commands
- `cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr` configures the recommended CMake build.
- `cmake --build build` builds the compiler, runtime, and tools.
- `cmake --build build --target docs` builds documentation (requires doxygen).
- `./run_tests.sh` runs Qore tests from `examples/test/` (expects a built `qore`/`libqore`).
- `./run_tests.sh -d <subdir>` runs a subset of tests, e.g. `./run_tests.sh -d http`.
- The tests of the binary modules (`modules/*/test/`) are not in `examples/test/`; run them by naming their
  directories in `QORE_TEST_EXTRA_DIRS`, e.g. `QORE_TEST_EXTRA_DIRS="modules/ml/test" ./run_tests.sh -d qore/misc`.
  CI runs every module's tests this way (`examples/test/docker_test/test-*.sh`).
- **After editing any `qlib/` `.qm`/`.qc` source, rebuild that module's qmod target**
  (`cmake --build build --target <Module>-qmod`) before testing. Each `qlib/<Module>.qmod` is a
  symlink to the AOT-compiled `build/qlib-qmod/` output and is preferred over the `.qm`/`.qc`
  sources, so source edits are silently ignored until the qmod is rebuilt — even with `qlib`
  prepended to the module path. Symptom: the edited code simply never runs (no error). The same
  applies to `build-debug/` when testing the debug build. The links are shared by the builds of the
  tree and lead to the build built last, but a qore of another build loads its own build's module
  in their place, or the source if its build has none (`design/aot-linked-module-sources.md`).
- The default build is a single compilation unit (SCU).  Check a change with the separate units (non-SCU) only when a
  change to `lib/` or `include/` adds, removes or reorders `#include`s, adds a header or moves declarations between
  headers, or when a changed `lib/*.cpp` or `lib/*.qpp` starts using a function, type, macro or constant that it did
  not use before (in an SCU build it can come from another unit's includes).  Then build only the changed `.cpp`
  object targets in a configured-only `-DSINGLE_COMPILATION_UNIT=OFF` tree (e.g.
  `ninja lib/CMakeFiles/libqore.dir/<file>.cpp.o`) and compile a one-line file that includes each changed header;
  never a full non-SCU build by default (CI's `check-build-separate-units` job is the full check).

## Coding Style & Naming Conventions
- C++ code uses 4-space indentation and braces on the same line; follow nearby file style.
- File naming is consistent by type: `.cpp`/`.h` for C++, `.q`/`.qm`/`.qc` for Qore, `.qtest` for tests.
- No formatter is mandated; keep changes minimal and match local conventions.
- A `thread_local` variable that other source files use (an `extern` declaration or a static data member in a header)
  is declared and defined `constinit` when it can be: its type is trivially destructible and its initializer is a
  constant expression (one initialized by a run-time call, even an `int`, cannot be).  Without it, code in another
  source file reaches it through a TLS init function (`_ZTH...`) that is never defined; with x86-64 clang 21 and GNU
  ld libqore fails to link (a hidden symbol in a PC32 relocation), while AArch64 Debian clang 21 links both forms
  (qore#8406).
- **Documentation tables use the Qore pipe format, never Markdown** — `|!Header|!Header` then
  `|cell|cell`, no trailing `|`, no `|---|---|` alignment row, literal pipes escaped as `\|`.
  A Markdown table renders as literal text in the generated HTML. See `design/doc-tables.md`;
  malformed tables fail the build (`QORE_DOX_TABLE_STRICT`, on by default in this repo).

## Release Notes
- The language release notes are in `doxygen/lang/`; see `design/release-notes.md`. **A new entry goes on the detail
  page of the release under development, in the section of its area**: `901_porting_*` (changes that can break code) or
  `902_new_features_*` as a `@par Title` block (`@parblock` for more than one paragraph), `903_module_changes_*` or
  `904_bug_fixes_*` as a bullet.
- The main page `900_release_notes.dox.tmpl` has only highlights: changes that most users notice or must act on. At a
  limit of the checker, a new highlight replaces or joins a less important one. A release without detail pages keeps
  its entries in the subsections there; never add text directly after a `@section qore_X_Y_Z` line or its summary.
- An `@ref` to an `@anchor`, a symbol or another manual needs a text in quotes, or the reader sees the id.
- In a merge, `doxygen/release-notes-tool.py import HEAD MERGE_HEAD` puts the entries of the other branch on the right
  pages.
- Entries are one-sentence summaries (at most four lines) that link (`@ref`) to the reference documentation, which
  holds the details; put any detail there first. Describe only changes relative to the last *release*: a fix to
  functionality that no release has shipped is not an entry.
- **Security behaviour changes bump the owning module's version** (see `doxygen/lang/120_modules.dox.tmpl`,
  `design/release-notes.md`):
  - Bump the **minor** version of the owning `qlib/` user module or external binary module (e.g. `ConnectionProvider`
    `3.2` -> `3.3`) so callers can floor on `%requires <Module> >= <version>`.
  - Bump relative to `origin/develop`: a version already on `develop` counts as published and bumps again; only a
    version bumped in a batch not yet merged to `develop` absorbs further changes — a later security or behaviour
    change in the same cycle, before the merge, adds its release-note line to that same version section and does not
    bump again.
  - Bundled binary modules (`modules/*`) track Qore's top-level `VERSION` and are not bumped independently.
  - Always add a module release-note entry; add a language release-notes entry only when released
    behaviour changes.
  - No automated checker enforces this rule (enforced in code review).
- Never end a quoted string with a backslash in doxygen text (`\c "\\"`, `"C:\\"`), and never escape only one of two
  quotes (`\"text"`): doxygen does not end a string at a quote after a backslash, also when the backslash is escaped,
  and shows the markup after it as text or drops it (anchors, sections, tables).  Write `<tt>\\</tt>` for a backslash,
  without quotes, and `\c "text"` for quoted text; a pair of escaped quotes (`\"text\"`, `\c "\"text\""`) is fine.
  A quote without a partner (`5" disk`) does the same: write `&quot;`; and do not put commands or tags in quotes.
  `doxygen/check-rendered-refs.py --sources` (in the `check-module-release-notes` CI job) reports every quoted string
  that takes in markup; the checker of the language release notes refuses every `\\"`.
- `python3 -I doxygen/check-release-notes.py` checks the structure (CI and the `docs-lang*` targets run it); check the
  rendered page with `cmake --build build --target docs-lang-final-fast`.

## Testing Guidelines
- Primary tests are Qore scripts under `examples/test/` with the `*.qtest` suffix; a binary module's own tests are in
  `modules/<module>/test/`.
- Prefer adding tests alongside similar modules and keep naming descriptive.
- A test must end every process it starts (servers, helpers, children): on Linux, `run_tests.sh` fails a test that
  leaves processes running and kills them, as a leftover process keeps a CI job's output open and so the job running.
- `run_tests.sh` fails a test that passed when a process that it started crashed and left a core dump, and prints the
  stacks: a test does not always check how a process ended, and the status of a pipeline is that of its last command.  A
  test that lets a process crash on purpose starts it with `ulimit -c 0`.
- A test that `run_tests.sh` times (with `timeout`, or `gtimeout` on macOS) runs as the leader of a process group of
  its own where perl or `setsid` is available (otherwise it is signalled alone); when it exceeds its time limit or the
  run is interrupted, every process of the group is ended with it (after its call stacks are dumped), on every
  platform.  A test must not rely on a process of its own outliving it, nor on being in the runner's process group.
- The runner searches build and source modules, then the external module directories configured with CMake. Older builds
  also accept existing directories under the source or build root from `QORE_MODULE_DIR`. To supply your own external
  module path, set `QORE_MODULE_DIR_ONLY=1` and `QORE_MODULE_DIR`. The runner keeps only existing directories under
  those same roots from `QORE_INCLUDE_DIR` unless you set `QORE_TEST_ALLOW_EXTERNAL_INCLUDES=1`.
- To run a test by hand with a copy of the modules (another worktree, for example), put the copy's `qlib` in
  `QORE_MODULE_DIR` as `run_tests.sh` does: with `%prepend-module-path` alone its modules are not library code
  (`get_module_hash().<module>.library` is `False`), and what they do for sandboxed code can be refused.
- Use `QORE_TEST_OPTS` and database env vars (for example `QORE_DB_CONNSTR`) when tests need external services.
- A test that uses `examples/test/ExecModeHarness.qm` declares `# test-exec-mode: children - <why>` when all its checks
  run in child processes that set their own `--exec-mode` (the CI jobs that run every test in one execution mode leave
  it out, as the default-mode jobs run the same children), or `# test-exec-mode: parent - <why>` when it also checks
  anything in its own process (code in its own `Program`, results it computes itself, its own options given to a
  child); `examples/test/runner/test_exec_mode_markers.py` enforces it.  Put in-process checks of a long harness test in
  a test of their own (ex: `qore/operators/hash-value-increment-exec-modes/hash-value-increment-in-process.qtest`).
  A test that does not use the harness declares `# test-exec-mode: children - <why>` when its checks run in child
  processes of its own binary (`QORE_ARGV[0]`) started without an execution mode, which run in the default mode in
  every job (ex: `qlib/RestSchemaActions/RestSchemaModuleLazyTypes-1.qtest`).
- The Linux CI jobs run every test; the macOS job runs only the tests that declare `# test-platform: macos - <why>` (on
  a line of its own after the `#!` and mode lines; `QORE_TEST_PLATFORM_SUBSET=macos ./run_tests.sh` runs the same
  selection).  Declare it on a test whose checks depend on the platform: the OS-facing C++ code (files, pipes, FIFOs,
  non-blocking I/O, sockets, DNS, HTTP/2 and HTTP/3/QUIC connections, TLS, WebSocket connections, processes, signals,
  fork, threads and cancellation, sandboxing and file-system policy, module and dylib loading, time zones, iconv
  encodings, stack limits), the JIT and AOT code generation and linking, the binary modules' native libraries, and
  the database drivers that run on macOS (SQLite3); not on tests of platform-independent logic (parity matrices,
  parsing, data provider metadata, REST schemas, SQL generation without a database), which the Linux jobs cover.  The
  reason names the mechanism, ex: `non-blocking File I/O, descriptor redirection and poll readiness of regular files`;
  `examples/test/runner/test_platform_markers.py` enforces the form.
- The Linux CI test jobs test a debug build, but for `test-alpine-arm64`, which tests the gcc Release build of
  `build-alpine-arm64` (whose stack frames that job checks, qore#8725); the other release build is the performance job's
  (`build-perf`/`test-perf`, x86_64).  A test whose checks apply only to a release build (budgets calibrated for one,
  such as the release stack budgets of `qore/stack/recursion-frame-budget.qtest`) declares `# test-release-build: <why>`
  (on a line of its own after the `#!` and mode lines): `run_tests.sh -P` selects it with the performance tests, so
  `test-perf` runs it on the release build, and the test jobs still run it.  The marker has no value, only the reason
  (unlike the `<value> - <why>` form of the markers above), ex:
  `# test-release-build: its release budgets are checked only in a release build`;
  `examples/test/runner/test_release_build_markers.py` enforces the form (#6540).
- A release build of the library (the macOS job's, `test-alpine-arm64`'s and the performance job's) has none of the
  builtins that only a debug build registers (`dbg_*()` and the other hooks of `init_debug_functions()`), so a test or a
  fixture that it runs calls them only under a guard: `%ifdef QoreDebug` for a direct call, which a release build cannot
  parse, or a check of `Option::HAVE_LIBRARY_DEBUGGING` that skips the case for a call by name (`call_function()`),
  which would otherwise raise `NO-FUNCTION`, or hang the test in a thread that another waits for.
  `examples/test/qore/misc/debug-builtin-guards.qtest` derives those builtins from the sources and reports the calls
  without a guard; a call whose guard it cannot see (a server's callback for the requests of cases that skip) takes a
  `# debug-builtin-guard: <where the guard is>` comment.
- `QORE_TEST_JOBS=<n>|auto ./run_tests.sh` runs n tests at a time (the macOS CI job runs as many as the VM has CPUs, the
  Linux test jobs as many as their pod's CPU and memory limits allow: `qore_ci_test_jobs` in
  `examples/test/docker_test/ci-resource-report.sh`) and prints each test's output whole when it ends.  Tests must
  therefore not share state: listen on port 0, write under their own `make_tmp_dir()`/`TmpDir`, and use names of their
  own for shared objects.  A test that cannot run beside others declares `# test-parallel: serial - <why>` (one at a
  time beside the others: a test that creates fixed-name objects in a database that the run cannot have to itself, such
  as the database of an ODBC connection) or `# test-parallel: exclusive - <why>` (alone: a test that reads the process
  limit of the machine to reach it, such as `qore/threads/max-threads-count.qtest`, must, or the tests beside it cannot
  fork; `examples/test/runner/test_parallel_runner.py` enforces it).  The reason names the shared resource; tests that
  interfere only by names they share are a bug: a PostgreSQL test takes a schema of its own with
  `examples/test/qlib/SqlUtil/PgsqlTestIsolation.qm`, a MySQL test a database of its own with `MysqlTestIsolation.qm`
  there, an Oracle test a schema (user) of its own with `OracleTestIsolation.qm` there (given
  `QORE_DB_CONNSTR_ORACLE_SYS`), a SQL Server test a database of its own with `MssqlTestIsolation.qm` and a Firebird
  test (JDBC, Jaybird 6) one with `FirebirdTestIsolation.qm` there, a SQLite test a file of its own, and a Redis,
  Memcached or MongoDB test random key prefixes or a database of its own.  A test that takes more than about two minutes
  is split into parts: its class adds each case with `addPartCase(<part>, ...)` and each `<name>-<part>.qtest` runs one
  part (ex: `ir/CMakeBuildHelpers.qc`); `examples/test/runner/test_split_tests.py` checks the parts.
- A test connects its clients to the address that its servers listen on: a server on `127.0.0.1` is reached at
  `127.0.0.1`, not at `localhost`, which resolves to `::1` first, where a test running beside it can listen at the
  same port number.  A test that needs the name `localhost` (a TLS host name check, an origin that must differ from
  `127.0.0.1`, a fallback from `::1`) listens on both loopback addresses, or holds the port on `::1`, and declares
  `# test-loopback: localhost - <why>`; `examples/test/runner/test_loopback_hosts.py` enforces it (#7469).
- A test runs a qcc executable through `ExecModeHarness::run_command()` (the ir tests through a `run_executable()`
  helper), never with `2>&1`, and checks its stdout and stderr apart from the module loader's warnings, which a stale
  AOT module puts on stderr; a qore run that the executable's output is compared with goes through it too.
  `examples/test/runner/test_qcc_executable_output.py` enforces it, with an allow-list of the runs that a warning
  cannot fail and lists of the tests still to convert, which may only shrink; it also reads commands built by
  concatenation or in a variable (#7799, #7805, #7818).
- A CI job runs all of its test suites, also when an earlier one fails, and ends with one summary of every failing
  suite and of its failing tests: the CI scripts run each suite with `qore_ci_suite` and end with
  `qore_ci_suites_summary` (`examples/test/docker_test/ci-suites.sh`; `examples/test/runner/test_ci_suites.py`
  checks it); a failed build still ends the job.  Run a new suite of a CI script the same way.
- The `check-build-warnings` CI job reports the compiler warnings in Qore's own sources (not in bundled third-party
  code) from the logs of the jobs that build Qore (`examples/test/docker_test/ci-build-log.sh`: the Linux build jobs,
  the macOS job, the build of separate compilation units, which shows warnings that the single unit hides, and the gcc
  release builds `build-perf` (x86_64) and `build-alpine-arm64` (aarch64)), by platform and build type, with
  `examples/test/docker_test/check-build-warnings.py`: it exits with 3, which the job allows, so a pipeline with
  warnings passes with a warning (an orange job) and the warnings are fixed in the next batch; keep the build free of
  them (qore#7757).
- `run_tests.sh` gives each test a `TMPDIR` of its own and reports what the test leaves there (`QORE_TEST_TMP_LEAKS`:
  `report` by default, `fail` in CI, `off` for the run's shared `TMPDIR`).  A test removes what it creates (use
  `TmpDir`/`make_tmp_dir()`), and makes UNIX sockets under `TestSocketDir` (`examples/test/TestSocketDir.qm`), whose
  short directory keeps socket paths within 104 bytes on macOS.  A test that still leaks is listed in
  `examples/test/runner/tmp-leak-known.txt` until it is fixed (qore#7817, qore#7823).
- The shards of a CI job are balanced by `examples/test/docker_test/test-durations.tsv`; refresh it from a green
  pipeline with `examples/test/docker_test/update-test-durations.py <pipeline ID>` after adding long tests or shards.
- The Linux CI build and test jobs run on the qore-test-base digests that `resolve-qore-test-base-images` resolves the
  tags to when the pipeline starts (`image: $QORE_TEST_BASE_<flavor>_<arch>_IMAGE`; a new job on a qore-test-base image
  uses one of these and, with `needs`, names the resolver); a tag published during a pipeline reaches only the next
  pipeline (design/ci-test-base-image-digests.md, `examples/test/runner/test_resolve_image_digests.py`).

## Running Tests Under valgrind
- `run_tests.sh` passes `examples/test/valgrind.supp` to every valgrind that a test starts (`VALGRIND_OPTS`); give it
  to a manual run with `--suppressions=examples/test/valgrind.supp`.  It suppresses library reports that are not
  errors (LLVM 21's JIT, ICU, Cyrus SASL, and the libraries that glibc's `__libc_freeres()` unloads at exit: ONNX
  Runtime and libgomp, qore#8693), each bound to the library's own frames, with the evidence or standalone
  reproduction in the file, never a report of Qore's own code (`qore/misc/ValgrindSuppressions-*.qtest` checks it);
  add a library false positive there only with such evidence.
- `run_tests.sh` and `examples/test/run-with-gate-env.sh` add `--keep-debuginfo=yes` to `VALGRIND_OPTS` on glibc 2.38
  to 2.41 (`getconf GNU_LIBC_VERSION`; not when it is already given), which the qore#8693 entries of
  `examples/test/valgrind.supp` (and of `qore.supp`, which has the same ones) need to match; a manual run there that
  loads the ml or ocr module and converts an encoding must pass it too.
- `run_tests.sh` and `examples/test/run-with-gate-env.sh` also pass `--fair-sched=yes` (`VALGRIND_OPTS`), and a manual
  run needs it too: Valgrind runs one thread at a time, and a busy thread does release its big lock (the valgrind manual
  says so) but often takes it straight back, so the background LLVM compile of `--exec-mode=jit` starved the threads a
  test waits for, and waits of 5 s failed that a native run completes in a millisecond
  (`qore/classes/Socket/close-while-resolving.qtest`, qore#8575, qore#8560, qore#8561); that cannot happen natively on
  more than one core, so such a timeout without the option is not a Qore error until it is reproduced with it.  The fair
  scheduler hands the CPU to the ready threads in turn, but it does not cure valgrind's 20-50x slowdown: a test with a
  short wait may still lengthen or skip it under valgrind (`testSkip()`).
- On x86_64, valgrind can report a conditional jump that depends on uninitialised values where a GCM tag is compared
  (seen with OpenSSL 3.5.5).  That is not a Qore error, and the tag is right: OpenSSL's `gcm_ghash_avx`
  (`crypto/modes/asm/ghash-x86_64.pl`) computes x XOR x with registers that are undefined at that point, which is
  always 0, but valgrind takes the result for undefined.  `OPENSSL_ia32cap=~0x40000000000000` in the environment hides
  the CPU's MOVBE bit from OpenSSL, which then uses `gcm_ghash_clmul` instead and keeps AES-NI.
  `examples/test/run-with-gate-env.sh` sets it when its command is `valgrind`, unless it is set already; give it to
  any other valgrind run of code that uses GCM (`run_tests.sh` does not set it, as valgrind has no option for it).  It
  can be removed when OpenSSL changes that code.
- On x86_64 with AES-NI, OpenSSL's AES-OCB code reads 16 bytes after its own table of offsets when data is given in
  several calls (https://github.com/openssl/openssl/issues/34408, seen with 3.5.5).  That is a defect of OpenSSL, not of
  the caller; `examples/test/valgrind.supp` suppresses exactly this read (give the file to a manual or gate run, see
  above), and a read after the caller's own input is still reported.
- Disable signal handling with `-b` (`--disable-signals`), for example
  `valgrind --fair-sched=yes qore -b --exec-mode=ir --enable-debug <test>` (PCRE2 JIT is disabled automatically under any Valgrind tool;
  set `QORE_PCRE2_NO_JIT=0` to force PCRE2 JIT on under Valgrind or `QORE_PCRE2_NO_JIT=1` to force the interpreter
  explicitly).  Qore wakes its signal handling thread
  with `SIGSYS`, and valgrind treats `SIGSYS` as a fault signal: a wake-up that arrives while the signal thread is
  outside a system call is delivered with its default action, and the process dies with "Bad system call" (exit
  code 159; the valgrind log shows "Process terminating with default action of signal 31 (SIGSYS)").  This happens
  with or without a Qore signal handler, at any wake-up including the one at exit; seen with valgrind 3.25.1 (musl)
  and 3.26.0 (glibc).
- The same applies to an executable that `qcc` built from a script: give it `-b` before the program's own arguments
  (`valgrind --fair-sched=yes ./prog -b --enable-debug <args>`; the AOT runtime reads its `-b`, `-d` and `--enable-debug` flags before
  the first other argument, see `qore_aot_read_executable_options()` in `lib/QoreAOTRuntime.cpp`), also if it was built
  from several sources or linked from `.qo` objects.
  `qcc` itself always runs without signal handling.
- With glibc 2.42 or later on Linux 6.13 or later, valgrind (up to at least 3.26.0) can report an invalid access "on
  thread N's stack, in frame #0, created by F" at the first store into the frame of a function with a large frame,
  just below a page boundary, rarely and mostly under load.  That is not a Qore error: glibc installs the guard pages
  of thread stacks with `madvise(MADV_GUARD_INSTALL)`, which valgrind does not track, so its records of the thread
  stacks overlap (https://bugs.kde.org/show_bug.cgi?id=514297, qore#8062); `-d -d` shows overlapping
  `stacks register` lines.  Run valgrind under `test/cpp/valgrind-noguard.c`, which makes that call fail so that
  glibc uses `mprotect(PROT_NONE)` guard pages, which valgrind tracks:
  ```
  cc -O2 -o build/valgrind-noguard test/cpp/valgrind-noguard.c
  build/valgrind-noguard valgrind --fair-sched=yes qore -b --exec-mode=ir --enable-debug <test>
  ```
- Run the tests and code that read or write Parquet or Arrow IPC data with the dataframe module with
  `ARROW_DEFAULT_MEMORY_POOL=system` under valgrind: the module allocates every Arrow buffer from Arrow's default
  memory pool, mimalloc in the Debian and Ubuntu Arrow packages, and valgrind reports an `Invalid free()` for every
  block of mimalloc, as it intercepts `free()` there but not `mi_malloc_aligned()` (#6210).
- A test of signal handling skips under `-b` (`HAVE_SIGNAL_HANDLING` is `False`).  To check one under valgrind, use a
  verification build whose `QORE_STATUS_SIGNAL` (`include/qore/intern/QoreSignal.h`) is another signal, such as
  `SIGUSR2`; never commit that change.
- Observed, not root-caused: one valgrind 3.25.1 run of `signals.qtest` on musl without `-b` stalled, with both
  threads waiting on valgrind's internal pipe.
- `exit()` ends the process without the library's cleanup, and valgrind reports the memory still in use then as lost:
  a `QoreValue` holds its node pointer with a tag in the high 16 bits, which valgrind's leak scan does not recognize
  as a pointer.  A script whose leak report should mean something must end normally.
- A forked child that ends with `_exit()` (the fork tests in `AsyncIoController/asyncio_unit_tests.qtest`, for
  example) reports its memory as lost for the same reason, and that noise hides real errors in the children.  Run such
  a test twice: once with `--leak-check=full --child-silent-after-fork=yes` for the parent's leaks and errors, and
  once with `--leak-check=no` so that the children's memory errors still show (a forked child that does not exec
  stays under valgrind; only `--child-silent-after-fork=yes` hides its output):
  ```
  valgrind --fair-sched=yes --leak-check=full --child-silent-after-fork=yes qore -b --exec-mode=ir \
      --enable-debug <test>
  valgrind --fair-sched=yes --leak-check=no qore -b --exec-mode=ir --enable-debug <test>
  ```

## Running Tests Under ThreadSanitizer
- Configure a build with `-fsanitize=thread` in the C, C++ and linker flags (a Debug build in its own directory, for
  example `build-tsan/`), build the `qore` target, and run with
  `LD_LIBRARY_PATH=build-tsan TSAN_OPTIONS="suppressions=test/cpp/tsan.supp die_after_fork=0 report_thread_leaks=0 log_path=<file>" build-tsan/qore -b ...`
  (`QORE_BINARY=build-tsan/qore ./run_tests.sh -d <subdir>` with the same environment).  Build the `qcc` target
  too: the tests that compile a program use the `qcc` next to `qore`, and fall back to an installed one, which crashes
  with a TSan libqore.
- `die_after_fork=0` is needed because TSan ends a forked child that starts a thread (the fork tests in
  `AsyncIoController/asyncio_unit_tests.qtest` do); TSan then exits with code 66 in the child, which a test reports as
  a failure.  `report_thread_leaks=0` is needed because a thread that the parent joined looks unjoined in the child.
- `test/cpp/tsan.supp` suppresses the reports in the libraries that are not built with TSan and that libqore loads
  (OpenSSL, whose atomic reference counts TSan cannot see; the JVM and Node.js/V8 of the jni and JavaScript modules).
  A report in the code of libqore or of this repository's modules is never suppressed there; fix it.
- A TSan report makes the process exit with code 66, so a test whose output has no failure can still fail under TSan.
- Some tests cannot run under TSan whatever the code does, and fail without a report from it: `misc/hashdecl.qtest` and
  `misc/deep-release.qtest` recurse past TSan's limit of 64K nested calls (it crashes in `__tsan::CurrentStackId`);
  `misc/stdio/stdio-startup.qtest` starts V8, which TSan cannot run.  The listener-address and concurrent module
  merge tests each exceeded the 300 second limit of `run_tests.sh` under TSan before they were split.
  Their timings under TSan are unknown for the individual parts (`misc/TestListenerAddresses-{1..5}.qtest` and
  `misc/module-loader/ConcurrentModuleProgramMerge-<n>.qtest`).
- The test cases that need `fork()` to wait for a change of the records of a thread or a Program are skipped in a TSan
  build (`dbg_is_tsan()`): `classes/Program/program-thread-containers-fork.qtest` and the cases concerned of
  `debug-records-fork.qtest`, `program-records-fork.qtest`, `thread-hub-fork.qtest` and
  `thread-program-records-fork.qtest` there.  These records have striped leaf locks, which a TSan build does not
  acquire before `fork()`, as TSan's deadlock detector handles at most 128 locks held by one thread (`QFLM_STRIPED` in
  `include/qore/intern/QoreForkHandlers.h`).  This is a property of the build, not an error of the library.

## Commit & Pull Request Guidelines
- Commit messages use a short type prefix such as `fix:`, `feat:`, or `refactor:` in a present-tense summary.
- Use `Revert` for rollbacks and `Merge` when bringing in upstream branches.
- Keep commits focused; include build/test commands run in the body when relevant.
- PRs should include a concise description, linked issues, and any required setup notes.
- Add screenshots or logs when changing CLI output.

## Security & Configuration Tips
- Avoid committing credentials; prefer environment variables for connection strings.
