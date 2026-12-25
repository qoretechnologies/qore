# A Module Installer and Package Index for Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Proposal, draft 5. Nothing here is implemented. Section 13 lists the decisions.

**Reviews:** drafts 1, 2 and 4 each had two independent reviews (all: agree with changes). Section 14 says what changed
and where this proposal differs from them. Draft 5 answers the reviews of draft 4 and has not been reviewed itself.

**Native packages:** building from source, as pip and npm do, was added by David Nichols on 2026-12-25.

**Direction (David Nichols, 2026-12-24):** Qore should have what pip and cpan are for Python and Perl. Demand will show
after the installer is released, in whether and how it is used.

## 1. Summary

Two parts that share one website and can be released separately:

- **A catalog** that says, for every module, which package provides it and how to get it on each system. It is generated
  from the built packages and shown by the website and the MCP server.
- **An installer**, called `qore-pkg` here, with a package index at `pkg.qore.org`. It finds, installs, updates and
  locks modules for a project, without root, on every platform. Anyone can publish through a reviewed pull request.

The first release installs **modules written in Qore** and **builds native modules from source** on the user's machine.
A native module that the system already provides is used as it is. Section 11 says what use of the first release would
lead to.

## 2. What exists

| Area | Today |
|---|---|
| Modules in Qore | 396 in `qlib` and 16 native ones |
| External modules | 37 repositories checked out beside Qore; all but `module-vss` have native code. They also hold 87 modules written in Qore |
| Debian 13, Ubuntu 26.04 | public testing repositories with 35 module packages each, amd64 and arm64, from an October snapshot; `oracle` and `markdown` are missing |
| Fedora, AlmaLinux, Leap | 36 packages prepared, not published (the repository returns 404) |
| macOS | a Homebrew tap with Qore only |
| Website, MCP | a page with 527 modules; an MCP server with `list_modules`, `search_docs` and four other tools |

Three rules of the loader decide the design:

1. **One version per process.** Module names are process-wide, so an environment has one version of each module.
2. **Where a module is found decides its trust.** Directories set before the library starts (`QORE_MODULE_DIR` and the
   standard ones) hold *library code*, which is initialized outside the sandbox of the code that loads it. A directory
   appended later is searched but does not hold library code (`222_sandboxing.dox.tmpl`, "Module Initialization").
3. **`QORE_MODULE_DIR` is searched first; appended directories are searched last.**

I tested rule 3 with a package directory that also holds a false `Util` module:

| Directory given with | Packages load and find each other | `Util` comes from |
|---|---|---|
| `QORE_MODULE_DIR` | yes | **the package directory** |
| unquoted `%append-module-path` | yes | Qore |

I tested rule 2 with a module whose initialization starts a process, loaded by a `Program` that may not start processes.
From `QORE_MODULE_DIR` it ran the process; from an appended directory it was refused.

So packages belong in an appended directory: they cannot replace a module of Qore, they get no library trust, and an
independently started `qore` process does not search it.

Four limits of this; I tested the first three:

- **The directory must not be within a trusted one.** With its parent in `QORE_MODULE_DIR`, the module above ran the
  process. `qore-pkg run` refuses an environment that is a trusted directory or within one, after resolving links.
- **Restrictions apply when a module is first loaded.** A module that unrestricted code has loaded can then be used by a
  restricted `Program` of the same process, as with all Qore modules.
- **Restricted code that loads a package first keeps it to itself.** After `load_module()` in a restricted `Program`,
  other code gets `LOAD-MODULE-ERROR` for that package. A host that shares a package with restricted code loads it
  first.

- **Qore can refuse native modules to restricted code** outside the trusted directories, for example under
  `PO_NO_UNCONTROLLED_APIS` ("The Trust Model of Native Code" in `222_sandboxing.dox.tmpl`). Here too, the host must
  load the module first. This includes database drivers that a restricted `Program` would load on demand.

The directory is visible to the whole process, so an optional module (`%try-module`) of Qore's own modules can also come
from a package of the project.

## 3. The first release

| In | Not in |
|---|---|
| modules written in Qore, with their data and translations | Qore modules compiled with `qcc` |
| native modules built from source on the user's machine | prebuilt native files, as pip's wheels; a build cache shared by projects; packages from a local directory |
| projects with a lock file | changes to system directories |
| `init`, `search`, `info`, `install`, `allow-build`, `update`, `remove`, `list`, `run`, `env`, `clean`, `pack`, `check` | running `apt`, `dnf` or `brew` |
| a public index, and private ones | accounts, uploads, a registry service |
| publishing by reviewed pull request | automatic publishing |
| Linux and macOS | Windows; a per-user environment (`--global`); `submit` and `outdated` commands |

**Packages contain source only.** One file per version works on every platform that Qore supports. For a module written
in Qore there is nothing to build. A native module is compiled on the machine that uses it, against that machine's Qore,
C++ runtime and libraries. A prebuilt file would have to match all of these, and we would have to publish it again for
every platform and for security fixes of the libraries in it.

**What this means for content.** All 37 external repositories can become packages, not only `module-vss`, the one
without native code. macOS gains most: no native module is packaged for it today. The price is that a user needs a
compiler, CMake, the development files of Qore and of the libraries that the module uses.

### What pip and npm teach

| From | What they do | Here |
|---|---|---|
| both | one command installs a package, compiled from source where needed | the same |
| pip | prefers a prebuilt wheel, else builds the source distribution, and keeps the result in a cache | source only at first; a project keeps its own builds |
| pip | builds in a temporary environment with declared build requirements | a temporary directory with declared requirements |
| npm | `package.json` and a lock file; `npm ci` fails if they disagree | the same; plain `install` fails if they disagree |
| npm | since version 12, blocks install scripts of dependencies until the project approves them, by default by version | builds need approval too, but by the user: a cloned project cannot approve its own |
| npm | continues with a warning when it blocks a script, so the failure shows later | an unapproved build is an error, and nothing is installed |
| npm | nested `node_modules` with several versions of a package | not possible: a Qore process has one version of a module |
| npm | scoped names (`@org/name`) | no: a scope would not separate the modules, whose names are global in a process |

A package **cannot update a module that ships with Qore**, because Qore's is found first. That is deliberate: replacing
standard modules is how a package would attack other code.

## 4. Using it

```
$ qore-pkg init                      # creates qore-project.json
$ qore-pkg install FancyReport       # a package or a module name
FancyReport 1.2.0 (MIT) needs:
  TextLayout 2.0.1   to be installed
  pgsql 3.1.0        to be BUILT FROM SOURCE: this runs the package's build on this machine
                     or install the system package qore-pgsql-module (Debian 13)
Build pgsql 3.1.0? [y/N] y           # remembered for this user
$ qore-pkg run report.qr
```

| Command | Action |
|---|---|
| `search <words>`, `info <name>` | find packages; show versions, license, requirements, declared domains |
| `install [<name>[@<version>]]` | add to the project; without a name, install what the lock file says; `--plan` only shows what would be done |
| `allow-build <name>` | approve building the version of a native package that the lock file has |
| `update [<name>]` | move to newer versions |
| `remove <name>`, `list` | remove from the project and the lock file, with what nothing else needs; list |
| `run <script> [<args>]` | run a script with the project's packages |
| `env`, `clean` | print the environment's directory; delete environments and downloads that are not in use |
| `pack`, `check` | build a package and print its index entry; check it as the index does, which runs its code |

The version after `@` is the package's, not a module's. `run` uses the project that contains the script, and names it.
For a script outside a project, the project must be given with `--project <dir>`. `run`,
`check` and an approved build run package code; no other command does.

Plain `qore` never searches an environment: a user-writable directory that every Qore process searched could supply an
optional module to programs that never asked for it.

**Two files are committed.** `qore-project.json` has the direct requirements:

```json
{
  "schema": 1,
  "requires": {"FancyReport": ">= 1.2"},
  "requires_modules": {"json": ">= 3.0"}
}
```

`qore-lock.json` has every package, also the indirect ones:

```json
{
  "schema": 1,
  "packages": {
    "FancyReport": {"version": "1.2.0", "index": "public", "sha256": "<hash>"},
    "TextLayout": {"version": "2.0.1", "index": "public", "sha256": "<hash>"},
    "pgsql": {"version": "3.1.0", "index": "public", "sha256": "<hash>", "native": true}
  },
  "requires_modules": {"json": ">= 3.0"}
}
```

Modules of Qore and of the system are checked when installing and running, but not locked, because the system can change
them. If one is missing, `run` stops and names it. A native package that the system provides on one machine and
not on another stays in the lock file; section 5 says which is used.

**A lock file is a request, not proof.** It can come with a cloned repository, so it cannot name a server or a key, only
an index that the user has configured. Every package in it, also one already in the cache, must match a signed record of
that index: name, version and hash. Requirements are read from the signed records, and the lock file must cover them.

**Choosing versions.** The newest version that satisfies every requirement, going back to older ones on conflict; if
nothing fits, the message names the requirements that disagree. Only `install <name>`, `update` and `remove` change the
lock file.

### Where files go

- Downloads are kept in the user's cache by hash.
- `install` puts verified files and built modules into a new directory below `~/.local/share/qore-pkg/env/` and renames
  it into place when complete. Running programs keep the directory they started with.
- A record beside each environment says what it was made from: the hash of the lock file, which modules come from the
  system, and for native packages the build inputs listed in section 5. `run` compares it with the machine and stops
  with "run `qore-pkg install`" if anything differs.
- **No modules are in the project directory.** A cloned repository cannot bring modules that skip verification.
- `run` checks that the environment matches the lock file, has no extra files, and has no module that Qore or the system
  also provides, which could be installed later and would be found first. It then starts `qore` with that directory
  appended.

`run` needs **one change to Qore**: a command-line option, `--append-module-dir <dir>`, that does what the unquoted
`%append-module-path` directive does, but takes exactly one absolute directory. It is applied after the library has
started, which is when the trusted directories are fixed, and before any module is loaded. Editors (`qls`) and `qcc`
need the directory too; `qore-pkg env` prints it. Parsing a program runs the initialization of its modules, so the
documentation must say to use `env` with `qcc` or `qore --parse-only` only for projects that one would also run.

A program that starts another `qore` process must start it with `qore-pkg run` if it needs the packages.

**Upgrading Qore.** Modules written in Qore are not tied to a Qore build. `run` checks the `qore` range of each package.
Native modules were built for one libqore: when it changes, `run` stops, and `qore-pkg install` builds them again. The
approval stays valid, as it is for the package's content.

## 5. Packages

A package is one file, `<name>-<version>.tar.gz`, with `package.json` and a `modules/` directory. Any tar tool can open
it, and libqore already has gzip.

```json
{
  "schema": 1,
  "name": "FancyReport",
  "version": "1.2.0",
  "description": "Reports from database queries",
  "license": "MIT",
  "repository": "https://github.com/example/fancy-report",
  "qore": ">= 3.1",
  "requires": {"TextLayout": ">= 2.0", "pgsql": ">= 3.0"},
  "requires_modules": {"json": ">= 3.0"},
  "provides": {"FancyReport": {"version": "1.2", "domains": []}}
}
```

This example is fictional.

- `requires` names **packages** and package versions. `requires_modules` names **modules** that Qore or the system
  provides. `provides` has each module's own version, which `%requires` checks.
- `pack` writes `provides` from the module declarations and proposes the requirements from `%requires` and
  `%try-module`. The author confirms them, since `load_module()` can load a module by a name computed at run time.
  `%try-module` becomes an optional requirement, which is reported and not installed.
- `modules/` can hold single `.qm` files, separated modules (`.qm`, `.qc`, `.ql`), `.i18n` directories and data files.
- **Every module in the archive must be in `provides`.** A compiled file, an undeclared module anywhere, or a module
  that another package of the environment provides is an error.
- **No install scripts.** Installing a package written in Qore only unpacks files; its code first runs when a program
  loads it. Only a native package has a build, below.

### Native packages

A native package has a complete CMake project in `src/`, with its Qore modules and data, and no `modules/` directory.
Its `package.json` also has this:

```json
{
  "build": {
    "system": "cmake",
    "options": {"NATS_USE_BUNDLED": "ON"},
    "libraries": [
      {"pkgconfig": "openssl >= 3.0", "debian": "libssl-dev", "fedora": "openssl-devel", "homebrew": "openssl@4"}
    ],
    "sources": [
      {"name": "nats_c", "url": "https://example.org/nats.c-3.12.0.tar.gz", "sha256": "<hash>"}
    ],
    "data": ["share/qore/example"]
  }
}
```

**CMake is the only build system.** All 37 external repositories use it with Qore's CMake package. `system` leaves room
for another. `pack` leaves out version control files, build directories and compiled files.

**System or build.** This is decided for the whole package, because `xml`, for example, provides a native module and
many Qore modules that belong together:

| The system has | Result |
|---|---|
| every module of the package, in versions that satisfy every requirement | the system's modules are used; nothing is built |
| none of them | the package is built; the message also names the system's package, if the catalog has one |
| only some, or a version that does not fit | an error that names them. The system's modules are found first, so a build could not replace them |

**Approval.** A build runs commands of the package with the user's rights, before any program is run.

- `install` shows all builds that are needed, also for indirect requirements, with their index, license, downloads and
  libraries. It asks before the first one starts.
- The approval is for one package, version and content hash of one index, for one project. It is stored in the user's
  own directory. **Nothing in the project can approve a build,** because the project can come from someone else.
- Without a terminal, as in CI, builds must be named on the command line (`--allow-build pgsql@3.1.0`) or in a file
  outside the project. Otherwise `install` fails and installs nothing. `--no-build` refuses all builds.

npm stores approvals in the project. That protects its owner from changed dependencies, but not a user from a project.

**The build:**

1. Check for CMake, a C++ compiler, the development files of this Qore, and the libraries. If something is missing, name
   all of it with the system's package names, and stop. CMake can still find more to be missing.
2. Get the `sources` from the index, which has a copy of each, and check their hashes. Unpack them to a new directory
   for this build, since a build can change them (`nats` does). Tell CMake where they are, with
   `FETCHCONTENT_SOURCE_DIR_<NAME>`, where the name is in upper case and otherwise unchanged.
3. Configure in a new temporary directory against the Qore that will run the module, with CMake's downloads and
   `QORE_BUILD_AOT_MODULES` off, and with the paths of libraries that Homebrew keeps out of the standard ones. The
   environment has none of the user's tokens and passwords.
4. Build, and install with `DESTDIR` into a staging directory, as Qore's CMake package installs to absolute paths.
5. Take the modules named in `provides`, their translations, licenses, and the declared data. Another module, or one
   that is missing, is an error.
6. Move the result to its final place, delete the staging directory, and load each module with a new `qore` process in
   the final search order. Check that it was loaded from there.

**This is not a sandbox.** An approved build can read the user's files and use the network, and switching off CMake's
downloads does not stop other commands. Undeclared downloads are found by the index's CI, which has no network.

**When a build is used again.** The environment's record has the package's hash, the hashes of its sources, the build
options, the path and hash of libqore, the module API, the platform, the compiler's version, and the paths and versions
of the linked libraries. `install` builds again if any of them differs, and `install --rebuild` always. The module API
alone is not enough, since functions are added without changing it, and a successful load does not prove that a module
fits: missing functions can show only when they are called.

**Limits of the first release:**

- Requirements between native packages at build time must come from the system (`xmlsec` needs `xml`, for example).
- A module that finds its data by a path fixed when it was compiled, as `treesitter` does, must first be changed to find
  it relative to the module.
- Local directories cannot be used as packages. For development, `qore --append-module-dir` is enough.
- Packages from Git addresses are not supported.

**If a build fails,** the message names the package and the step, and shows the end of the log and its path.

**Native code has no sandbox.** The restrictions of a `Program` reach only as far as the module declares functional
domains for its functions and checks them; nothing stops native code that does not. This is so wherever the module is
found. `info` and `install` mark native packages.

**Trial (2026-12-25, Linux):** I built three modules from clean source against the installed Qore, without root, with
`DESTDIR` staging. None of the repositories needed a change.

| Module | Configure and build, on a large server | Used from a private directory, with the system's copies out of the search path |
|---|---|---|
| `uuid` | 1 s | created a UUID |
| `sqlite3` | 2 s | ran a query |
| `xml` | 11 s, in a process without a network, with the libxml2 source given to CMake | parsed XML; loaded `SoapClient`, `WSDL`, `WebDavHandler` and `CargoXmlDataProvider`; made a SOAP client from a WSDL |

`xml` also installs two programs and translations outside the module directories. Programs are not part of the first
release. Translations in Qore's shared directory need a way to be found in an environment.

## 6. The index

Static files on `pkg.qore.org`: one JSON file per package with all its versions, one that maps modules to packages, one
for searching, and the package files. No database and no service has to run, a CDN can cache all of it, and a mirror is
a copy.

- **Package files are copied to the index** when a version is accepted and never change. Links to the author's release
  would not do, since release files can be replaced.
- **A bad version is yanked:** not chosen any more, but still installed from a lock file, with a warning. A **revoked**
  version (malware) is refused also from a lock file.
- **Names** are unique without regard to case, which macOS file systems need, although Qore compares them exactly. Names
  of modules of Qore and of our external repositories are reserved; only the repository that has the module today can
  publish it, as `module-vss` would.

**Signatures.** Two keys, both RSA, with JWS signatures (RS256) that `jws_verify()` of Qore's `json` module checks, so
no new cryptographic code is needed:

| Key | Where | Signs |
|---|---|---|
| Root | offline; its public key ships with `qore-pkg` | `keys.json`: the valid index keys and a version number that only rises |
| Index | protected GitHub environment | the manifest: the hash of every index file, a serial number that only rises, and an expiry date |

- **A stolen index key** is replaced by one offline signature of a new `keys.json`. Clients refuse the old key as soon
  as they see the new version. Replacing the root key needs a new release of `qore-pkg`.
- **The client accepts only RS256** and only keys it knows, whatever the signature's header says: `jws_verify()` also
  supports HMAC, with which a public key could be misused as a secret.
- **The client remembers** the highest key version and serial of each index. It refuses lower ones, and a different
  manifest with the same serial.
- **The manifest is valid for 14 days** and is signed again every day by a scheduled job, also when nothing is
  published. A failure of that job raises an alert. An expired manifest stops `install` and `update`, with a message
  that also mentions a wrong clock.
- **Offline:** `install --offline` uses the last verified manifest and shows its age. It cannot know newer revocations.
- **Revoked versions** that the client knows of are refused by `install` and by `run`, also in an existing environment.
  `run` does not use the network.

**Private indexes** are the same files on any server, with their own root key. The user configures the address and the
key; a project cannot. Each package is bound to one index, also when another package requires it, and a name that is
private is never looked up in the public index. A local directory can be used without a signature if the user says so.

## 7. Publishing

Submission and review run on GitHub, in a public repository `qoretechnologies/qore-packages` that holds one JSON file
per package. A submission is a pull request that changes one of these files.

1. The author runs `qore-pkg pack` and attaches the package file to a tagged release of their own repository.
2. The author opens a pull request with the entry that `pack` printed: address, hash and manifest.
3. **Automatic checks** run as a GitHub Actions job for pull requests from forks, which gets no secrets and only a
   read-only token. It downloads the package and its declared sources, with size limits, and checks hashes, archive,
   manifest, license, names and requirements. A Linux container then builds native packages and loads the modules. The
   declared libraries are installed first, by names that match a strict pattern; then the network is cut. Time, memory
   and disk are limited.
4. **A person reviews and merges.** Branch protection requires the checks, a review of the latest commit, and approval
   by the code owners (the team `package-reviewers`), also for every change to workflows and scripts.
5. **After the merge** a job from the main branch repeats all checks except building and loading the modules, which
   would run package code. This is needed because a pull request from a fork can change the workflow that checks it. The
   job then copies the package and its sources to the index's storage, builds and signs the index, and replaces the
   manifest last. Only one such job runs at a time. If a check fails, nothing is published, the reviewers are notified,
   and the merge is reverted.

The signing key is in a protected GitHub environment. Limiting that to the main branch does not limit it to one
workflow, so changes to workflows need the same review.

**macOS** runners have no such container, so unreviewed native code is not built there. After approval and before the
merge, a reviewer starts the macOS build on a new virtual machine without secrets. The package's page shows on which
platforms a version was built.

What a submission may change, and what the reviewer checks:

| Submission | Review |
|---|---|
| New package | the name is not misleading or a near copy; the repository exists and belongs to the submitter; the description is accurate; a look through the code, and for a native package its build files, for anything clearly harmful |
| New version (only adds an entry; a new download or library is pointed out) | the pull request comes from a recorded owner of the package; the release is in the recorded repository; new requirements or declared domains make sense |
| Change of owner (only the owners) | the present owner agrees in the pull request |
| Yank or revoke (only that mark) | asked for by an owner, or decided by the reviewers for malware |

The package's file records the numeric GitHub IDs of its owners and repository, since names can be changed and taken by
someone else. The review is not a security audit, and the website says so.

Bad packages are reported with an issue form, or privately through GitHub's vulnerability reporting. GitHub gives us
identity, history, discussion and notifications, so we keep no accounts or passwords. Julia's General registry works
this way. The index is only files, so submissions could move elsewhere without a change to the installer.

GitHub runs the process, but people must be in the review team. It starts with David Nichols alone. GitHub does not let
an author approve their own pull request, so David's own packages need a second reviewer or an administrator's merge
with the reason written in the pull request. A second reviewer should join before outside authors depend on the index.
Automatic merging of new versions needs proof of which repository and workflow built the file (GitHub artifact
attestations) and waits until the reviews become a burden.

## 8. The catalog

For each module the catalog says that it comes with Qore, that a named package has it on a given system, or that it is
not available there.

- **It is generated from the published packages.** They already contain
  `/usr/share/qore/metadata/<package>/<module>.qm.meta.json`, which shows that `SoapClient` belongs to `xml`. A list by
  hand would drift, and names are not regular: `module-sybase` is `qore-freetds-module`. Native modules are found by the
  `.qmod` files in the packages.
- It is kept per system, release and architecture, with the date of the last successful install and load test.
- The website shows it on `/modules/`; `list_modules` of the MCP server gains the same data; `qore-pkg` uses it for
  native requirements.
- It holds package **names**, not commands. The website and `qore-pkg` have the command for each system and accept only
  names that match a strict pattern, so that a changed catalog cannot inject a command.

This is useful before the installer exists, and does not depend on it.

## 9. Website and MCP

The site gets a page per package and a search over both catalog and index. The MCP server gets one new tool,
`get_package`, and never installs anything. Text by third parties is escaped on the site. The MCP server returns only
short plain fields of it, never a README, because it can contain instructions meant for coding agents. No signing key is
on the web server.

## 10. Security

| Threat | Answer |
|---|---|
| Changed file or web server | hashes in a signed manifest |
| Old index that hides a fix | serial number and expiry date |
| Stolen index key | replaced by the offline root key |
| Lock file from an untrusted project | every package must match a signed record of an index that the user configured |
| Pull request that disables its own checks | code owners review workflow changes; after the merge, the main branch's workflow repeats all checks that run no package code |
| Cloned project that wants to run a build | only the user can approve a build |
| Package replaces a module of Qore | searched last; reserved names; the client refuses it |
| Package gains library trust | the directory is appended after startup and refused within a trusted one |
| Look-alike names | a person reviews every new name |
| Private name taken in the public index | each package is bound to one index |
| Hostile archive | only files and directories; no links, `..`, absolute paths, special modes or names that differ only in case; limits on count, size and unpacked size |
| Hostile package or build in the index's CI | no secrets, no network, separate from signing |
| Hostile build | runs only after the user approves that content; reviewed; declared downloads with hashes. **Not prevented:** an approved build has the user's rights |
| Library with a known vulnerability | a build uses the system's libraries, which the system updates; downloaded sources are the package author's duty |
| Hostile code in a package | **not prevented.** It runs with the rights of the program that loads it; a `Program` restricts native code only as far as the module declares its domains |

pip, npm and cpan do not solve the last row either, and the documentation must say so. A program that itself runs
untrusted code has Qore's sandbox, which applies to packages with the limits in section 2.

## 11. After the release

The installer sends no usage data. We look at what is public or on our own server:

| Observation | Next step |
|---|---|
| Packages by several authors outside the project | proof of origin and, with TUF metadata first, automatic merging |
| Downloads, but few outside authors | publish more of our own modules as packages |
| Many failed or slow builds reported on one platform | prebuilt files for that platform, first for the modules most asked for |
| Mostly private indexes (visible only in questions and issues) | better mirroring and offline use |
| Little of any of this after two Qore releases | keep the catalog; stop extending the installer |

Download counts include CI and mirrors, so the number of authors is the better sign.

## 12. Steps

1. **Catalog** (qore#10032). Generator, website, `list_modules`. Independent of the rest. *Done when* every module has a
   provider or "not available" for each published system, and each named package passed an install and load test.
2. **Installer, experimental** (qore#10033), in two parts that are released together: first packages written in Qore,
   then native packages. `--append-module-dir`, `qore-pkg`, the index and its CI, and documentation for authors. Its
   schema may still change. *Done when* a new user on Linux and macOS can install a package and run a program with it,
   the same with `sqlite3`, `pgsql` and `xml` built from source, with a query through each driver and a use of
   `SoapClient`, an outside author can publish by following the
   documentation, a replacement of the index key has been practised, and tests cover every row of section 10 that has an
   answer.
3. **Stable.** File formats and commands are fixed after feedback from the first packages.
4. **Growth** by section 11.

Our own modules become packages one at a time, starting with those that need only common libraries. `nats`,
`treesitter`, `xml` and `zmq` can download source while building and must declare it first. Modules that need a product
installation, such as `oracle`, can be packages, but the user must install the product.

Homebrew packages of our modules are then less urgent. They remain the faster way to install on macOS.

**Continuing work:** keeping the packages of our own modules building on Linux and macOS, reviewing pull requests,
signing and key care, yanking, answering reports of bad packages. It grows with success, and someone has to own it from
the first release.

## 13. Decisions

Decided by David Nichols on 2026-12-24, and on native packages on 2026-12-25:

| Question | Decision |
|---|---|
| Native modules | compiling from source is supported, with pip and npm as guides; replaces "only modules written in Qore" |
| Submission and review | a defined process; GitHub if it is suitable (section 7) |
| Review team | David Nichols, for now |
| Name of the command | `qore-pkg` |
| Qore release for `--append-module-dir` and the installer | 3.1 |
| Licenses in the public index | any OSI-approved license, shown before installing |

## 14. What the reviews changed

Accepted from the first reviews: packages are no longer put in `QORE_MODULE_DIR`; no per-user directory in libqore; no
prebuilt native files; files are copied to our storage; a person reviews every change; CI is separated from signing; the
catalog holds names, not commands; the installer never runs system package managers; the archive checks; a corrected
example and counts.

| Point | Reviewers | This proposal |
|---|---|---|
| Build the installer now? | both: only after demand is shown | yes, small and experimental: demand cannot show without it (David's direction) |
| Signing | first reviewer 1: maintained TUF, reviewer 2: one Ed25519 signature; then both: RSA is acceptable with a plan for replacing keys | RSA with an offline root key (section 6); TUF before any automatic publishing |
| Project directory | reviewer 1: explicit trust for each project; then both: no question needed to run a project's own script | no question; `--project` for a script outside the project |
| Trust of project packages | reviewer 2: decide explicitly | not library code |

From the second reviews: the limits of the package directory, lock files checked against signed records, key replacement
and daily signing, checks repeated after the merge, permanent GitHub IDs, and a smaller first release.

From the reviews of draft 4: only the user approves builds (npm lets the project do it), system or build is decided for
a whole package, a full record of build inputs, data files, separate directories for sources, macOS builds only after
review, and no shared build cache or local directories in the first release.

## 15. Not verified

- How many people would use or publish packages.
- That `qore-pkg` is free as a name: GitHub and Homebrew searches found nothing; other registries were not searched.
- The load time of larger packages, which are parsed from source on every start. A local compiled cache could follow.
- `--append-module-dir` itself, which does not exist yet: the tests used the `%append-module-path` directive on Linux.
- How the file system rules of a sandbox apply when restricted code is the first to load a package.
- Source builds on macOS, or with a Qore from system packages. The trials were on one Linux machine that has all
  libraries.
- Builds of `nats`, `zmq` and `treesitter` with sources given to CMake.
- How long builds take on a small machine.
- Windows.
