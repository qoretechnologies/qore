# The qmod Build Cache

Copyright (C) 2026 Qore Technologies, s.r.o.

## Status

Implemented, off by default.  A build configured with `-DQORE_QMOD_CACHE_DIR=<dir>` looks every in-tree AOT module
(`qlib/*.qm`, `qlib/<Module>/`) up in a content-addressed cache in `<dir>` before qcc compiles it, and stores what qcc
writes after a compile.  CI uses it to keep the qmods of the build jobs between pipelines.

Relevant code:

- `tools/qore-qmod-cache.py`: the cache (`context`, `exec`, `verify`, `sign`, `signer-check`, `check-openssl`,
  `stats`, `prune`)
- `cmake/QoreMacros.cmake`: `QORE_QMOD_CACHE_SETUP()` (the context target and the launcher) and
  `QORE_USER_MODULE_AOT_RULES()` (puts the launcher before the qcc command of each module)
- `CMakeLists.txt`: the `QORE_QMOD_CACHE_DIR` option
- `test/docker_test/qmod-cache.sh`: the CI steps (the job's cache directory, the guard, pruning, statistics)
- `examples/test/cmake/test_qmod_cache.py`: the tests

Related: [AOT Modules of a Build Tree and Their Sources](aot-linked-module-sources.md) (the loader's staleness
rules), [AOT Object Files and Module Artifacts](aot-object-files-and-module-artifacts.md) ("AOT Module Runtime
Identity", "Module Metadata Section").

## The rule

A cached module is used only when qcc, run again, would write the same module, and the module loader would use it.
A miss costs one compile; a wrong hit tests or ships code that no compiler of the commit wrote.  So every input that
can change what qcc writes is part of the key, inputs are compared by content, and anything that cannot be checked
makes the module a miss (it is compiled as without the cache) or *uncacheable* (compiled and not stored).

## The key

A module's dependency list is known only after it is compiled, so the lookup has two steps, as ccache's direct
mode: the **base key** covers the inputs known before the compile; under it, each earlier compile left an **entry**
with the dependencies it found and their content.  An entry whose dependencies all still have that content is a hit,
and its **result key** (the base key, the dependency records and the optional module records) is the module's key.

|!Part|!Inputs|!Where
|Build context|The qcc format fingerprint `qcc-format.stamp`: the AOT runtime identity's sources (`_qcc_format_sources`, and `@builtin-domains`, the functional domains of the builtins) and `@build-config` (build type, compiler and its version, compiler flags, system, processor, pointer size, LLVM version)|`context`
|Build context|The AOT runtime identity that qcc reports (`qcc --version`); the build fails before any qmod if it reports none|`context`
|Build context|The content of every file in `lib/` and `include/`, of `qcc-main.cpp`, `CMakeLists.txt` and `cmake/third-party-sources.cmake`, of the generated headers in `<build>/include` (but `git-revision.h`), and the compile flags and link commands of libqore and qcc (`CMakeFiles/{libqore,qcc}.dir/{flags.make,link.txt}`)|`context`
|Build context|The Qore options of the CMake cache, the build type, the C and C++ compilers, `LLVM_DIR` and the macOS deployment target, SDK and architectures|`context`
|Build context|The probe of optional external modules (`qore-aot-probe.stamp`) and the AOT link configuration (`aot-link.conf`)|`context`
|Build context|The link driver qcc runs (`cxx` of `aot-link.conf`) and its version, the linker and its version, the macOS SDK version, the operating system (`ID`, `VERSION_ID`, macOS version), the C library (glibc or musl and its version), the system and machine|`context`
|Build context|The versions of bison and flex, which generate libqore's parser and scanner; the content of the LLVM library and of every shared library libqore and qcc are linked with (their patch versions are not in `/etc/os-release`); `/etc/localtime` (the time zone of parse-time dates when `TZ` is not set)|`context`
|Build context|The content of `tools/qore-qmod-cache.py`, of `tools/qore_qami.py` (the metadata record parser it shares with `tools/check-debian-artifacts.py`) and the cache schema|`context`
|Base key|The qcc command line (absolute paths of the source and output, optimization level, prefix maps), its working directory|`exec`
|Base key|Every environment variable named `QORE_*` or `QCC_*` except those in `ENV_EXCLUDED_NAMES`/`ENV_EXCLUDED_PREFIXES`, and `CC`, `CXX`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`, `MACOSX_DEPLOYMENT_TARGET`, `SDKROOT`, `LD_LIBRARY_PATH`, `LD_PRELOAD`, `DYLD_*`|`exec`
|Base key|Every variable that `QORE_QMOD_COMPILE_ENV` or `QORE_QMOD_COMPILE_ENV_<name>` assigns or unsets for the module, whatever its name (`exec --key-env`; not the cache's own `QORE_QMOD_CACHE_*`); a variable that the compile does not get is keyed as unset, qore#8654|`exec`
|Base key|The module's own sources: every file of a module directory (but the qmods linked into it), or the `.qm` file, and the sources the build lists for it (`exec --source`; a symbolic link is keyed by its target)|`exec`
|Base key|The files of `QORE_QMOD_COMPILE_DEPENDS` and `QORE_QMOD_COMPILE_DEPENDS_<name>` (`exec --source-content`): their content, symbolic links followed, as make and ninja follow them (a link by its target and the content behind it, a directory by its entries, a FIFO or device by its type only); a relative entry that is not a target is the file that CMake takes for it (the current source directory's if it exists there, else the current binary directory's); an entry with a generator expression is keyed by each file of the list that it gives (one `--source-content` argument each, none for an empty value; a `,` or `>` outside its generator expressions is literal text), a relative one by both files that CMake can take for it, the current source directory's and the current binary directory's, either recorded as missing if it does not exist (`--source-content-dir`, `--source-content-binary-dir`), as CMake takes one when it generates the build system and a file of the same name can appear in the other directory later; a file or directory is read once per key however many links lead to it (by its real path); a path that the key reaches twice and that changed between the two reads compiles the module without the cache; a dependency nested more than 100 links and directories deep, or of more than 100,000 entries, compiles the module without the cache; after the compile, each one is checked to be as it was keyed, and a module whose dependencies changed while it was compiled is not stored, qore#8654|`exec`
|Entry|Every file the module's depfile lists, by content: the module's own sources, the sources of the modules it requires, the binary modules it loads, include files|`exec`
|Entry|For each source of another in-tree module, that module's key, which covers its own dependencies: the key is transitive (a Merkle construction); it covers that module's compile dependencies too, so a change to one of them changes the keys of the modules that require it (qore#8654), which a new build tree therefore compiles again, while an incremental build compiles them again only if the module's qmod changed|`exec`
|Entry|For each module it requires (the dependencies in its metadata record), the files in the module path that the loader could load for it, by path: a module that appears in a directory searched earlier would be loaded instead|`exec`
|Entry|For each `%try-module` request that failed when the module was compiled (read from the module's metadata section), every candidate file for that module in `QORE_MODULE_DIR` and the loader's standard module directories, with its content|`exec`

### Why the whole of libqore, not just the AOT runtime identity

The AOT runtime identity covers the contract between generated code and the runtime: the loader refuses a module
compiled for another identity.  It does not cover what qcc *emits*: qcc parses the module with the whole of libqore
(the parser, parse-time type resolution, the signatures of the builtin functions and classes, constant folding,
which can call builtin code), so a change to any of them can change the generated code or make a module fail to
compile, with the identity unchanged.  An in-tree incremental build accepts that (it rebuilds qmods only when
`qcc-format.stamp` changes), and `QORE_GET_QCC_DEPS()` does not for a build against an installed Qore, for the same
reason.  CI compiles every module with the commit's qcc today; a cache keyed on the identity alone would test modules
compiled by an earlier qcc whenever libqore changed outside the identity's sources (28% of the develop commits of
October 2026, against 11% that changed the identity), and a change that breaks the compile of a qlib module would
pass.  So the build context covers every libqore and qcc source, and the cache hits for the commits that change no
libqore source (about 60% of them), and for every module not affected by a qlib change.

### Why the transitive dependencies

qcc's depfile (`--depfile-module-deps=source`) lists the sources of the modules a module requires *directly*; the
module also sees the declarations of what those modules re-export, and their own dependencies.  A key built from the
depfile alone would keep `AftershipRestClient` (which requires `ConnectionProvider`) when `Util` (which
`ConnectionProvider` re-exports) changes.  The key of each in-tree module dependency is in the entry, and that key
covers the module's own dependencies, so a change anywhere below a module changes its key.  The cache writes each
module's key into `<build>/qmod-cache-index/<digest of the module's source root>.json` when it compiles or supplies
the module; a dependent finds a source's module as the nearest indexed directory above the source, or the source
itself, and uses the key only while the qmod is the one recorded (size, modification time, inode).

Since qcc lists the modules a module requires directly or not (the fix of
[AOT Modules of a Build Tree](aot-linked-module-sources.md) "The sources of a module"), the depfile alone covers the
sources of the transitive dependencies; the keys of the module dependencies stay in the entry all the same: they also
carry each dependency's own candidate-file and optional-module records (which a depfile cannot express), and keep the
cache correct for a qcc without the fix.

A dependency the key cannot cover makes the module uncacheable: a file that the module's sources include with
`%include` and that its depfile does not list (a qcc from before the fix of
[AOT Modules of a Build Tree](aot-linked-module-sources.md) "The sources of a module" lists no included files; one
included by a name that cannot be resolved here, such as one starting with an environment variable, counts as not
listed; no qlib module includes a file), a missing file, a Qore module source (`.qm`, `.qc`)
of a module that was not built through the cache in this build tree (a module from outside the tree), and an AOT
module that is not one of the tree's.  A binary (C++) module is covered by its content.

### Why the candidate files of the required modules

The depfile names the files qcc loaded, not why it found them: a module file that appears in a directory searched
before the one qcc loaded a module from (a module installed in an earlier directory of `QORE_MODULE_DIR`, a binary
module built in the tree where an installed one was found before) would be loaded instead by a new compile, while
the files the entry names are unchanged.  So the entry records, for each module the module requires, the files in
the module path that are candidates for it, and a hit needs the same list.

The modules a module requires are those of its metadata record's dependencies and every module of its compile-time
closure (`required_module_names()`): qcc leaves the modules required with `%requires(reexport)` out of the
dependencies (the module descriptor's hard dependencies, which the loader loads before it maps the module, so a
re-exported module that requires the module back would make a cycle), and a module sees the declarations of what it
re-exports, so a module that appears for a re-exported module must make it a miss as well.  Version 2 of the
metadata record names the closure: every module the module was compiled against, directly or not, re-exported ones
too, as qcc loaded them; version 3 adds the restrictions that the module's directives gave its dependencies (AOT
format version 44), and version 4 the functional domains that it declares in its header, the dependencies it requires
only after its header and the domains its own code restricts (AOT format version 45), which the cache reads but does
not use.  No module name is taken from the depfile, whose files are no reliable sign of a module (a
file that a module includes may be named `<x>.qm` for a module `x`), and a file the module includes is never taken for
the source of a module from outside the tree, whatever its name.  A module whose record has another version (version
1, written before the closure was recorded, version 2, before the version 3 fields, or version 3, before the version 4
fields; the metadata section is in no
release, and the loader refuses them too) is never stored and never a hit: `exec` compiles it and stores nothing, and a hit checks the stored module's
record.  The guard checks the same list.

### Why absolute paths

The key has the absolute paths of the sources, the build tree and the module path, and is not made relative to the
source and build roots: a qmod records the absolute paths of its sources (statement locations, its depfile and
fingerprints), so a module compiled in another checkout would carry the wrong ones, and the loader would not use its
depfile (whose target must be the module).  CI keeps the checkout path stable instead (see "CI").

### Module path directives

A module whose sources have `%prepend-module-path` or `%append-module-path` (with or without environment variables),
or whose metadata record has module path directories of its own, is not stored: the modules those
directives make qcc find are not in the candidate-file records.

### Why the failed optional modules

The loader refuses an AOT module compiled when a module it requested with `%try-module` was unavailable, once that
module can be loaded (`AOT-MODULE-STALE`, `QoreModuleManager::findAvailableOptionalModule()`).  Such a module is not
in the depfile.  qcc records the failed requests in the module's metadata record (`QoreAOTModuleFileInfo`), which
the cache reads from the module (the record is found by its magic, must parse completely and name the module, and
must be the only one; otherwise the module is uncacheable), and records every candidate file of each such module in
the module path (`<name>-api-<x>.<y>.qmod`, `<name>.qmod`, `<name>.qm` in each directory and in a directory of the
module's name).  An entry is used only while the candidates are the same: a module that appears is a miss.  The
directories searched are those of `QORE_MODULE_DIR` and the loader's standard ones, even with `QORE_MODULE_DIR_ONLY`,
which can only make more modules misses.

### What is not an input

- The git revision (`git-revision.h` is left out of the generated headers): since qcc no longer records it in an
  artifact's build information (`examples/test/ir/AOTArtifactReproducible.qtest`), nothing in a qmod depends on it.
  Before that, a hit supplied a qmod naming an older commit, and the audit failed after every commit.
- The build directory of the cache, the cache settings (`QORE_QMOD_CACHE_*`), and the test variables of CI
  (`QORE_TEST_OPTS` and others, `QORE_DB_CONNSTR*`, which may hold credentials): neither qcc nor libqore reads them,
  which `test_qmod_cache.py` checks against every `"QORE_..."` literal in `lib/`, `include/` and `qcc-main.cpp`.
- `PATH`: the link driver and linker are recorded as the files that qcc runs, with their versions.
- The kernel version of the build host, and the versions of the system libraries libqore links other than the C
  library: they do not change what qcc writes for a given compiler, LLVM and linker.  An image that changes them
  changes the operating system version, which is in the context.

## Checks

### On a hit

Before a cached module is used:

1. every dependency of the entry must still have its recorded SHA-256 digest (stricter than the loader, which
   compares the size and the XXH64 hash of each source when its modification time differs), and each in-tree module
   dependency its recorded key;
2. every failed optional module must have the recorded candidates, and every module it requires the recorded
   candidate files;
3. the result key must be the digest of the entry;
4. each stored file must have the SHA-256 digest the entry records (a damaged entry is removed);
5. the stored module must contain the AOT runtime identity of the build;
6. the stored depfile must name the module's path (the loader uses a depfile only for the module its rule names);
7. the stored module must have a metadata record of the version that qcc writes (version 4; `tools/qore_qami.py`).

The depfile, the fingerprints, the paths of the optional modules (`<qmod>.d.optional`, see
`aot-linked-module-sources.md`) and then the module are each renamed into place, and the module and depfile are
compared with the entry's digests after the copy.  Anything unexpected makes the module a miss.

Reading the cache never fails a build: any exception while an entry is read or checked (malformed JSON, JSON nested
deeper than the parser's recursion limit, a file of another type) makes the entry invalid, and a job that writes the
cache removes it.  A store that fails leaves the compiled module (only a key collision fails the build, see below), and
a failure while trimming the entries of a base key after a store is only logged.

### When storing

A module is stored only when qcc wrote the module, the depfile, the fingerprints and the optional module paths, the module contains the
build's identity, the depfile names the module, every source still has the size and modification time qcc recorded
in its fingerprint and every dependency has one (a source written during the compile, or one qcc could not hash, is
no stable input), every dependency can be covered (see
above), and the metadata record can be read and has the version that qcc writes.

### The CI guard: `verify`

After the build, `qore-qmod-cache.py verify --build-dir build --qcc build/qcc --require-sidecars` fails the job when:

- qcc reports another identity than the build's `qore_aot_runtime_identity.h`;
- any qmod of the build (supplied, compiled, or one the cache did not see) does not contain the build's identity, or
  its sidecar records another one;
- a module the cache supplied is no longer the module it supplied, its depfile or source fingerprints are not the ones
  it supplied (the loader decides from them whether the module is current), its depfile names another module or
  lists other dependencies, a dependency changed after the module was supplied, or its unavailable optional modules
  differ.

### Key holes: a failed audit or a key collision

A failed audit, or a store that finds another module than qcc wrote for the same key (another job stored the key
first), means that the key misses an input, so no entry of that cache can be trusted.  The job fails, so that someone
finds the input, and the cache the job writes to is quarantined first: its directory is renamed out of the way at
once, so that no later job reuses an entry of it (the next build is cold), and a prune deletes it an hour later, when
no job can still be reading it.  Removing only the entry that was audited would leave the others that the same hole
let in.  A cache of another trust level that the job only reads is left to its own jobs, whose audits find the same.

The other jobs of the same build compute their keys with the same input missing, so none of them stores a module
after the hole was found (qore#8707): in a parallel build, a job that found no entry once the cache was quarantined
would otherwise compile the module and store it in the cache that replaces it, and the next build would reuse it.  The
failing job marks the build tree as tainted (`<build>/qmod-cache-tainted`, whichever cache the entry came from), and
a store checks the mark and writes its entry under a shared lock on `<build>/qmod-cache-tainted.lock`, which the
failing job holds exclusively while it writes the mark and quarantines the cache.  A store that held the lock first
ends before the quarantine, so its entry goes with the quarantined cache; a store that takes it later finds the mark
and stores nothing: there is no window between the two.  The `context` command, which runs at the start of every
build before any qmod, removes the mark, so the taint is that build's only.  A tombstone in the cache, refusing the
stores of the same build context, was not chosen: it would also refuse other build trees, and keep refusing until the
context changed, which an input that the key misses (an environment variable, for example) does not change.

The taint covers the jobs of the one build tree, until its next build: other build trees that share the cache, and
the next build of this tree, store with the same hole until it is found and added to the key (the audit that finds it
again quarantines again).  A marked tree whose lock or mark cannot be written does not store; if the mark alone cannot
be written, the cache is still quarantined under the lock, and the later stores of the build can go to the cache that
replaces it.  With the Makefile generator, make runs each goal of one invocation in a make of its own, and each runs
`context`: `make -k <goal> <goal>` after a failed audit removes the mark before the second goal's jobs (Ninja, and a
make of one goal, run it once).  Two builds that run at the same time in one tree are not supported: the second's
`context` removes the first's mark.

A quarantined entry cannot be replayed: the cache has an epoch (`<root>/epoch`, a random value made when its first
entry is stored), every entry carries it and its signature covers it, and an entry of another epoch is invalid.  The
quarantine moves the epoch with the directory, so the cache that replaces it gets a new one, and an entry of the
quarantined cache that is put back with its valid signature (from the quarantined directory before prune deletes it,
or from a backup) is a miss.  What this does not stop is someone who can write the cache putting back the whole
directory, epoch and all: only the jobs of protected refs can (see "Trust levels").

An object that no valid entry backs (damaged, forged, or left by an interrupted store) is replaced when its key is
stored again; that is no collision.

### The audit

`QORE_QMOD_CACHE_AUDIT=<rate>[:<seed>]` makes `exec` compile a sample of the hits again (a rate from 0 to 1, chosen
by the module's key and the seed) beside the restored module, and fail the build unless qcc writes the same module
byte for byte and the same dependency list.  qcc's output is reproducible: the same inputs give the same bytes
(measured for every qlib module on macOS/arm64, and the test with the real qcc checks it), and the output path is not
in the module.  A failed audit means that the key misses an input (or that qcc stopped being reproducible); either
way no hit can be trusted, so the build fails.  CI audits a small sample in every pipeline; `1` audits every hit.

## The cache directory

`<dir>/qore-qmod-cache-2/entries/<base key>/<result key>.json` and `<dir>/qore-qmod-cache-2/objects/<result key>/`
(`qmod`, `qmod.d`, `qmod.d.fingerprints`, `qmod.d.optional`).  An object is written to a temporary directory and
renamed into place,
an entry with a temporary file renamed over it, so concurrent builds (`make -j`, several jobs sharing a host
directory) never see a partial entry; the first object stored for a key wins.  At most 8 entries are kept under one
base key.

No symbolic link below the cache directory is followed (the cache directory itself may be one, as the link through
which CMake reaches a mount path with spaces): each directory is opened with `O_NOFOLLOW` from its parent's
descriptor and each file with `O_NOFOLLOW`, so a link in the place of an entry, a base key directory, an object or one
of its files makes the entry invalid; a job that writes the cache, and prune, remove the link itself, never what it
points to.  Entries are written with a new file renamed over the old one in the same directory, which replaces a
link rather than writing through it.

### Trust levels

Whoever can write to a cache directory can make a build use a module that qcc never wrote, and the digests in an
entry only prove that its files were not changed after the entry was written.  So only the jobs of protected refs
write the CI cache, and every job checks that an entry was written by one of them:

- `protected/<job name>`: written only by the jobs of protected refs (`CI_COMMIT_REF_PROTECTED=true`).  Each entry
  they store (the entry with the digests of its files) is signed with the Ed25519 private key
  `QORE_QMOD_CACHE_SIGNING_KEY`, a protected CI variable that only they get, and they use only entries that verify.
  Without the key, a job of a protected ref builds without the cache, so it never accepts an unsigned entry.
- The jobs of other refs only read it: their runner mounts `protected/` read-only (and runs no privileged pods, which
  could mount it again), and they use only entries that the public key `QORE_QMOD_CACHE_VERIFY_KEY` (not secret)
  verifies: with the public key a job can check an entry but cannot sign one, so an entry that anyone without the
  private key wrote, even into a directory they can write, is a miss.  They write no cache that another job reads (no
  cache of their own across jobs: a job-local one would only serve the job itself), so one ref cannot poison
  another's build, nor abuse a quarantine.  Without the public key they build without the cache.

The signatures are made and checked with the `openssl` command (OpenSSL 3: `pkeyutl -rawin` with Ed25519; macOS's
LibreSSL has no Ed25519, so the MacPorts or Homebrew one is used, or `QORE_QMOD_CACHE_OPENSSL`): Python's standard
library has no asymmetric signatures, and an HMAC key would let every job that checks entries also forge them.  A
check costs one process (about 8 ms), once per module looked up.  A job with a key but no OpenSSL 3 builds without
the cache: `qore_qmod_cache_setup` checks for the command (`check-openssl`) and does not enable the cache, and `exec`
compiles every module without it.  The guard checks the signatures of the entries the cache supplied; without
OpenSSL 3 it treats the build as one without the cache, and fails only for a module that the cache supplied all the
same (its signature cannot be checked).  qcc gets none of the cache's settings
(`QORE_QMOD_CACHE_*`) in its environment, nor does any other command the cache runs (openssl, the compiler and linker
whose versions are in the context).

### The private key

The private key is only ever used after the build, so that no process of the build can see it:

- `QORE_QMOD_CACHE_SIGNING_KEY` is the path of the key's file (a CI variable of type File); key text in the variable
  is not accepted.
- `qore_qmod_cache_setup` takes it out of the environment before anything else, into an unexported shell variable, so
  that make, the compilers, bison, qcc and qore never get the key or its path; `signer-check` (which gets the path on
  its stdin) checks that it is an Ed25519 key that signs, that its public key verifies the signature and that it is
  `QORE_QMOD_CACHE_VERIFY_KEY` when that is set (else the public key is exported for the build).  A key that does
  not pass leaves the job without the cache.
- During the build, `exec` stores entries unsigned (`QORE_QMOD_CACHE_SIGN_AFTER_BUILD=1`); an unsigned entry is a miss
  for every job, and `exec` refuses to use the cache at all when `QORE_QMOD_CACHE_SIGNING_KEY` is in its environment.
- `qore_qmod_cache_finish` runs the guard, and only when it passes, `sign`: it reads the key's path on stdin, and
  signs each entry the build stored (by its sidecars) when the cache still has that entry with those files; openssl
  gets the path as its `-inkey` argument (no copy of the key is made) and none of the cache's settings in its
  environment.  Then the path is forgotten, whether the guard passed or not, so nothing run after the build (the
  tests of `test-macos.sh`) has it.
- The value is never expanded on a command line: it is tested with `${VAR:+set}` and passed in here-documents, so
  that `set -x` does not print it (`test_ci_scripts_never_show_the_private_key` runs the setup, a build and the finish
  under `set -x` with sh, dash and bash and checks the trace, the environment of qcc, of openssl and of the shell
  after the build).

Signing after the guard also means that a build whose guard fails never publishes an entry.

A job of a protected ref on a runner that mounts `protected/` read-only uses it read-only
(`QORE_QMOD_CACHE_READONLY=1`).

### Concurrent jobs and pruning

Several jobs can share the directory.  Each object has a lock file, `objects/<result key>.lock` (`flock(2)`):

- a job holds a shared lock on an entry while it reads it (a hit) or stores it;
- an entry is removed only under an exclusive lock taken without waiting, so an entry that a job is reading is skipped,
  never removed; the entry and its object are renamed into `trash/` and then deleted, and the lock file is removed
  while the lock is held: a reader that was waiting for it finds no object and compiles the module;
- the lock file's modification time is the entry's last use: it is set when the entry is stored and on every hit
  when the cache can be written (a hit from a cache that cannot be written, or with `QORE_QMOD_CACHE_READONLY=1`,
  still succeeds and records nothing);
- one job prunes at a time (`prune.lock`, taken without waiting: a job that finds another one pruning skips its own
  prune and says so);
- a lock file is created with `O_CREAT | O_EXCL`, and a job that gets `EEXIST` opens the file that exists (created
  again if it was removed meanwhile): macOS's `openat()` with `O_CREAT` and without `O_EXCL` fails with `ENOENT` in a
  process that loses the race to create a file, so jobs started at once failed (qore#6234).

The hits of the jobs that only read the cache (the jobs of other refs) are not recorded, so an entry that only they
use ages out after `--max-age-days` without a hit by a job of a protected ref.  Recording them was considered and
left out, because it is not safe: the record would have to live in a directory that those jobs can write and that
the protected jobs' prune reads, which is the writable shared cache that the trust levels exclude.  A forged record
cannot make a build use a wrong module, but it could keep chosen entries alive and push the protected jobs' own
entries out under the size cap (or grow the record without bound), so a job of any ref could degrade the cache of the
protected ones.  Such entries are those of a ref that branched from an older protected commit; the cost is a compile
after a week, and their branch's next merge brings current entries.

Without working locks (a file system that does not propagate them, possibly the virtiofs share of a macOS VM between
VMs, which has not been tested), a removal can race a reader; the reader's checks (each stored file's digest before the
copy, the module, depfile and fingerprints digests after it, the entry's signature) then make the module a miss, so
the cost is a compile, never a wrong module.

Nothing in the cache grows without bound: each job prunes its own cache by size and age and the caches of the other
job names by age (a renamed or removed job's cache empties out within `--max-age-days`), quarantined caches and the
leftovers of interrupted stores and removals go after an hour, and no ref has a cache of its own.

`prune` removes, in this order: orphans older than an hour (an object without an entry, an entry without an object,
an interrupted store or removal; a younger one can be a store in progress, and an object a job holds is skipped),
quarantined caches older than an hour, the entries not used for `--max-age-days`, and then the least recently used
entries while the cache is larger than `--max-size` MiB.  It never removes entries because one build did not use
them: the directory is shared.  At most 8 entries are kept under one base key, the most recently used ones.  It prints one line:
the hits and misses of `--build-dir`, and the size of the cache before and after pruning, with what it removed and the
entries it skipped because a job was reading them.

Each qmod gets a sidecar `<qmod>.qmod-cache.json` (`hit`, `miss` or `uncacheable`, the key, and for a hit the entry),
which `verify`, `stats` and `prune` read.

## Environment of `exec`

|!Variable|!Effect
|`QORE_QMOD_CACHE_DISABLE=1`|compile every module and store nothing
|`QORE_QMOD_CACHE_READONLY=1`|look modules up, store nothing
|`QORE_QMOD_CACHE_AUDIT=<rate>[:<seed>]`|audit a sample of the hits (see above)
|`QORE_QMOD_CACHE_VERIFY_KEY=<key>`|the Ed25519 public key, as its PEM text (several lines, as a CI variable of type env_var holds it) or the path of a file with it: use only entries signed with the private key; write nothing, unless:
|`QORE_QMOD_CACHE_SIGN_AFTER_BUILD=1`|store entries unsigned, for `sign` to sign after the build (see "The private key")
|`QORE_QMOD_CACHE_SIGNING_KEY`|must not be set: `exec` then uses no cache (only `sign` uses the private key, whose file path it reads on stdin)
|`QORE_QMOD_CACHE_OPENSSL=<path>`|the OpenSSL 3 command for the signatures
|`QORE_QMOD_CACHE_TEST_CORRUPT_RESTORE=1\|.d\|.d.fingerprints`|for the tests only: a restored file is damaged after the copy

## CI

The cache of the CI jobs is a directory of the host that the runner mounts into every job: a directory of professor
mounted into the macOS VM, and a directory of each Kubernetes node mounted into the build pods.  The runner names it
in `QORE_QMOD_CACHE_DIR`; `test/docker_test/qmod-cache.sh` uses `protected/<job name>` in it (see "Trust levels"),
written by the jobs of protected refs and read by the others, and builds without the cache when the variable is not
set, the directory is not mounted, or the job lacks its key.  The key has absolute paths, so the checkout path of a
job must not change between jobs (`GIT_CLONE_PATH`, which the runner must allow, for a runner whose default path has a
concurrency number in it).  After every build it runs the
guard and prunes the job's cache directory (`QORE_QMOD_CACHE_MAX_AGE_DAYS`, default 7, and `QORE_QMOD_CACHE_MAX_SIZE_MB`,
default 3072, set in `.gitlab-ci.yml`) and the other job names' caches by age, and prints the statistics line.

A host directory costs no network transfer and no object store, and keeps the cache across branches and pipelines;
on Kubernetes a node only has the modules of the jobs that ran on it, so the hit rate depends on how jobs land on
nodes (the statistics line of each job shows it).  The runner configuration that mounts the directories is described
in `design/qmod-build-cache-runners.md`.

## Measurements

professor (macOS 26, arm64, 24 cores), release build, `make -j8`, 392 qmods, other builds running in parallel:

|!Build|!Time|!Notes
|Without the cache|127 s|every module compiled
|Cold (empty cache)|128 s|every module compiled and stored: the cache costs about 1%
|Warm (new build tree, all hits)|34-72 s|depending on the host's load; a no-op `make` of the same tree takes 16 s, a hit about 0.1 s
|Warm with `QORE_QMOD_CACHE_AUDIT=1`|134 s|every hit compiled again: all 392 byte for byte the same
|`Mime.qm` changed|162 s|344 modules compiled: exactly Mime and the modules that require it, directly or not
|`QoreRepl.qc` changed|69 s|1 module compiled

The cache of one build is 324 MiB (126 MiB with `gzip -1`).
