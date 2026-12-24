# A Module Installer and Package Index for Qore

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Proposal, draft 2. Nothing here is implemented. Section 13 lists the decisions.

**Reviews:** draft 1 had two independent reviews (both: agree with changes). Section 14 says what changed and where this
proposal differs from them.

**Direction (David Nichols, 2026-12-24):** Qore should have what pip and cpan are for Python and Perl. Demand will show
after the installer is released, in whether and how it is used.

## 1. Summary

Two parts that share one website and can be released separately:

- **A catalog** that says, for every module, which package provides it and how to get it on each system. It is generated
  from the built packages and shown by the website and the MCP server.
- **An installer**, called `qore-pkg` here, with a package index at `pkg.qore.org`. It finds, installs, updates and
  locks modules for a project, without root, on every platform. Anyone can publish through a reviewed pull request.

The first release installs **modules written in Qore**. Modules with native code still come from the system's package
manager, and the installer says which package to install. Section 11 says what use of the first release would lead to.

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

So packages belong in an appended directory: they cannot replace a module of Qore, they get no library trust, and child
processes do not inherit them.

## 3. The first release

| In | Not in |
|---|---|
| modules written in Qore, with their data and translations | native code, compiled `.qmod` files |
| projects with a lock file | changes to system directories |
| `search`, `info`, `install`, `update`, `remove`, `run`, `check`, `pack`, `submit` | running `apt`, `dnf` or `brew` |
| a public index, and private ones | accounts, uploads, a registry service |
| publishing by reviewed pull request | automatic publishing |

**Why Qore modules only.** One file works on every platform. It needs no rebuild when Qore changes, which is packaging's
largest cost, and no libraries for which we would have to publish security fixes. A native module is tied to the module
API, to the libqore that has the functions it uses, to a C++ runtime and to system libraries. On macOS a second copy of
OpenSSL in the process would conflict with the one of Homebrew's Qore.

**What this means for content.** Our own external modules mostly depend on native code and stay in system packages, so
the index opens nearly empty. It serves modules by other authors, modules that companies share internally, and new
modules of ours that need not wait for a Qore release. `module-vss` is a candidate for the first package. A package can
depend on a native module, such as `pgsql`, that the system provides.

A package **cannot update a module that ships with Qore**, because Qore's is found first. That is deliberate: replacing
standard modules is how a package would attack other code.

## 4. Using it

```
$ qore-pkg init                      # creates qore-project.json
$ qore-pkg install FancyReport       # a package or a module name
FancyReport 1.2.0 (MIT) needs:
  TextLayout 2.0.1   to be installed
  pgsql >= 3.0       NOT FOUND: on Debian 13, install the package qore-pgsql-module
$ qore-pkg run report.qr
```

| Command | Action |
|---|---|
| `search <words>`, `info <name>` | find packages; show versions, license, requirements, declared domains |
| `install [<name>[@<version>]]` | add to the project; without a name, install what the lock file says |
| `update [<name>]`, `outdated` | move to newer versions; show what is behind |
| `remove <name>`, `list` | remove; list |
| `run <script> [<args>]` | run a script with the project's packages |
| `pack`, `check`, `submit` | build a package; check it as the index does; prepare the pull request |

`--global` uses a per-user environment in place of a project, for tools and experiments. It too takes effect only
through `qore-pkg run`. Plain `qore` never searches it: a user-writable directory that every Qore process searched could
supply an optional module (`%try-module`) to programs that never asked for it.

**Two files are committed.** `qore-project.json` has the direct requirements. `qore-lock.json` has, for every package,
the exact version, index and SHA-256, and the version ranges needed from modules of Qore and of the system. Those are
checked when installing and running, but not locked, because the system can change them.

**Choosing versions.** The newest version that satisfies every requirement, going back to older ones on conflict; if
nothing fits, the message names the requirements that disagree. Only `install <name>` and `update` change the lock file.

### Where files go

- Downloads are kept in the user's cache by hash.
- `install` unpacks verified files into a new directory below `~/.local/share/qore-pkg/env/`, named after the hash of
  the lock file's content, and renames it into place when complete. Running programs keep the directory they started
  with.
- **No modules are in the project directory.** A cloned repository cannot bring modules that skip verification.
- `run` checks that the environment matches the lock file, then starts `qore` with that directory appended.

`run` needs **one change to Qore**: a command-line option, `--append-module-dir <dir>`, that does what the unquoted
`%append-module-path` directive does. Editors (`qls`) and `qcc` need the directory too; `qore-pkg env` prints it.

**Upgrading Qore.** Nothing installed is tied to a Qore build. `run` checks the `qore` range of each package and names
one that does not fit.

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
  "requires": {"TextLayout": ">= 2.0"},
  "requires_modules": {"pgsql": ">= 3.0"},
  "provides": {"FancyReport": {"version": "1.2", "domains": []}}
}
```

This example is fictional.

- `requires` names **packages** and package versions. `requires_modules` names **modules** that Qore or the system
  provides. `provides` has each module's own version, which `%requires` checks.
- `pack` writes `provides` from the module declarations and proposes the requirements from `%requires` and
  `%try-module`. The author confirms them, since `load_module()` can load a module by a name computed at run time.
- `modules/` can hold single `.qm` files, separated modules (`.qm`, `.qc`, `.ql`), `.i18n` directories and data files.
- **No install scripts.** Installing only unpacks files; a package's code first runs when a program loads it.

## 6. The index

Static files on `pkg.qore.org`: one JSON file per package with all its versions, one that maps modules to packages, one
for searching, and the package files. No database and no service has to run, a CDN can cache all of it, and a mirror is
a copy.

- **Package files are copied to the index** when a version is accepted and never change. Links to the author's release
  would not do, since release files can be replaced.
- **A bad version is yanked:** not chosen any more, but still installed from a lock file, with a warning. A **revoked**
  version (malware) is refused also from a lock file.
- **Names** are unique without regard to case, which macOS file systems need, although Qore compares them exactly. Names
  of modules of Qore and of our external repositories are reserved.

**Signature.** One manifest lists the hash of every index file, a serial number that only rises and an expiry date, and
is signed off the web server. The client has the public key, refuses a lower serial than it has seen, and refuses an
expired manifest for `install <name>` and `update`. Installing from a lock file whose packages are in the cache works
offline. The signature is a standard JWS with RSA (RS256), which `jws_verify()` in Qore's `json` module checks, so no
new cryptographic code is needed. The client ships with a second key, whose private part is kept offline, to replace the
first.

**Private indexes** are the same files on any server. They are configured by the user, never by a project file alone,
and each package is bound to one index. A name that is private is never looked up in the public index.

## 7. Publishing

Submission and review run on GitHub, in a public repository `qoretechnologies/qore-packages` that holds one JSON file
per package. A submission is a pull request that adds one version to one file.

1. The author runs `qore-pkg pack` and attaches the package file to a tagged release of their own repository.
2. `qore-pkg submit` prints the entry (address, hash, manifest) and opens the pull request page. The author can also
   write the pull request by hand.
3. **Automatic checks** run as a GitHub Actions job for pull requests from forks, which gets no secrets and only a
   read-only token: only that package's file changes, no published version changes, the hash matches, the archive and
   manifest are valid, the license is OSI-approved, the names are free, the requirements can be met, and the modules
   load in a container without a network.
4. **A person reviews and merges.** Branch protection requires the checks and one approval from the GitHub team
   `package-reviewers`.
5. **After the merge** a separate job, which runs no package code, copies the file to the index's storage, checks its
   hash again, builds the index and signs it. The signing key is in a protected GitHub environment that only the main
   branch can use; the second, offline key is not on GitHub.

What the reviewer checks:

| Submission | Review |
|---|---|
| New package | the name is not misleading or a near copy; the repository exists and belongs to the submitter; the description is accurate; a look through the code for anything clearly harmful |
| New version | the pull request comes from a recorded owner of the package; the release is in the recorded repository; new requirements or declared domains make sense |
| Change of owner | the present owner agrees in the pull request |
| Yank or revoke | asked for by an owner, or decided by the reviewers for malware |

The package's file records its owners' GitHub accounts. The review is not a security audit, and the website says so.

Bad packages are reported with an issue form, or privately through GitHub's vulnerability reporting. GitHub gives us
identity, history, discussion and notifications, so we keep no accounts or passwords. Julia's General registry works
this way. The index is only files, so submissions could move elsewhere without a change to the installer.

GitHub runs the process, but people must be in the review team. It starts with David Nichols alone. GitHub does not let
an author approve their own pull request, so David's own packages need a second reviewer or an administrator's merge,
which GitHub records. A second reviewer should join before outside authors depend on the index. Automatic merging of new
versions needs proof of which repository and workflow built the file (GitHub artifact attestations) and waits until the
reviews become a burden.

## 8. The catalog

For each module the catalog says that it comes with Qore, that a named package has it on a given system, or that it is
not available there.

- **It is generated from the published packages.** They already contain
  `/usr/share/qore/metadata/<package>/<module>.qm.meta.json`, which shows that `SoapClient` belongs to `xml`. A list by
  hand would drift, and names are not regular: `module-sybase` is `qore-freetds-module`.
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
| Package replaces a module of Qore | searched last; reserved names; the client refuses it |
| Package gains library trust | the directory is appended after startup |
| Look-alike names | a person reviews every new name |
| Private name taken in the public index | each package is bound to one index |
| Hostile archive | only files and directories; no links, `..`, absolute paths, special modes or names that differ only in case; limits on count, size and unpacked size |
| Hostile package in the index's CI | no secrets, no network, separate from signing |
| Hostile code in a package | **not prevented.** It runs with the rights of the program that loads it |

pip, npm and cpan do not solve the last row either, and the documentation must say so. A program that itself runs
untrusted code has Qore's sandbox. Because packages are not library code, a sandboxed `Program` that loads one applies
its restrictions to it.

## 11. After the release

The installer sends no usage data. We look at what is public or on our own server:

| Observation | Next step |
|---|---|
| Packages by several authors outside the project | proof of origin and automatic merging; TUF metadata |
| Downloads, but few outside authors | publish more of our own modules as packages |
| Repeated requests for native modules on macOS | Homebrew packages for them |
| Requests for native modules without root on Linux | a trial with one module and one baseline system |
| Mostly private indexes (visible only in questions and issues) | better mirroring and offline use |
| Little of any of this after two Qore releases | keep the catalog; stop extending the installer |

Download counts include CI and mirrors, so the number of authors is the better sign.

## 12. Steps

1. **Catalog** (qore#10032). Generator, website, `list_modules`. Independent of the rest. *Done when* every module has a
   provider or "not available" for each published system, and each named package passed an install and load test.
2. **Installer, experimental** (qore#10033). `--append-module-dir`, `qore-pkg`, the index and its CI, and documentation
   for authors. Its schema may still change. *Done when* a new user on Linux and macOS can install a package and run a
   program with it, an outside author can publish by following the documentation, and tests cover every row of section
   10 that has an answer.
3. **Stable.** File formats and commands are fixed after feedback from the first packages.
4. **Growth** by section 11.

Homebrew packages of `xml` and `pgsql` are a separate project for the packaging side, best after the 3.0 release: the
formula builds the development branch until then. If their Qore modules are shipped as source, they may not need a
rebuild for every Qore build; a trial has to show that.

**Continuing work:** reviewing pull requests, signing and key care, yanking, answering reports of bad packages. It grows
with success, and someone has to own it from the first release.

## 13. Decisions

Decided by David Nichols on 2026-12-24:

| Question | Decision |
|---|---|
| First release: modules written in Qore only | yes |
| Submission and review | a defined process; GitHub if it is suitable (section 7) |
| Review team | David Nichols, for now |
| Name of the command | `qore-pkg` |
| Qore release for `--append-module-dir` and the installer | 3.1 |
| Licenses in the public index | any OSI-approved license, shown before installing |

## 14. What the reviews changed

Accepted: packages are no longer put in `QORE_MODULE_DIR`; no per-user directory in libqore; no native binaries; files
are copied to our storage; a person reviews every change; CI is separated from signing; the catalog holds names, not
commands; the installer never runs system package managers; the archive checks; a corrected example and counts.

| Point | Reviewers | This proposal |
|---|---|---|
| Build the installer now? | both: only after demand is shown | yes, small and experimental: demand cannot show without it (David's direction) |
| Signing | reviewer 1: maintained TUF for executable packages; reviewer 2: one Ed25519 signature | one RSA signature with serial and expiry, using existing code; TUF if outside authors come |
| Project directory | reviewer 1: explicit trust for each project | no trust question. Modules are never in the project, and running its script already trusts it |
| Trust of project packages | reviewer 2: decide explicitly | not library code |

## 15. Not verified

- How many people would use or publish packages.
- That `qore-pkg` is free as a name: GitHub and Homebrew searches found nothing; other registries were not searched.
- The load time of larger packages, which are parsed from source on every start. A local compiled cache could follow.
- Windows.
