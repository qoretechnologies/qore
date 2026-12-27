# Language Release Notes

The release notes of the Qore language and its bundled modules are in
`doxygen/lang/900_release_notes.dox.tmpl` (page `release_notes`, the *main page*). A major release has hundreds of
entries, more than anyone reads in one place. The main page therefore has only the highlights of such a release, and
the complete lists are on *detail pages*, grouped by area. This document defines the pages, what goes where, the
editorial policy, the checker that enforces the structure, and the tool that moves entries between branches.

## Where a new entry goes

1. If the release under development has detail pages, the entry goes on the detail page of its kind, in the section of
   its area, normally at the end of the section. This is the normal case, and nothing else is needed.
2. The main page changes only if the entry is a highlight (see below). The full entry is on the detail page also then,
   and the highlight is a short text of its own.
3. If the release has no detail pages, the entry goes into the matching subsection of the main page.

A highlight is a change that most users notice or must act on:

- a change that breaks common code, or that most installations must act on when they upgrade;
- a feature that is a reason to upgrade, or that changes how typical programs are written;
- a new module or a change of a module that many programs use.

These are not highlights: a corner case, a stricter check of input that was already wrong, a change in one connector or
driver, a faster internal algorithm, and a fix of a bug that few users saw.

A new highlight at the limit of its subsection (see [Checker](#checker)) replaces a less important one or joins a
related one; the limits are not raised for it. A highlight is a few short sentences for a reader who does not know the
change: what is new or different, what to do, and a link to the documentation or to the area of the detail page. A
highlight about a security-related change says no more than its entry does, and not how a fault could be reached.

## Pages

| File in `doxygen/lang/` | Page | Entries | Stands for the subsections |
|---|---|---|---|
| `900_release_notes.dox.tmpl` | `release_notes` | highlights of a major release, all entries of a small one | |
| `901_porting_<X_Y>.dox.tmpl` | `porting_<X_Y>` | all changes that can affect existing code | `_compatibility` |
| `902_new_features_<X_Y>.dox.tmpl` | `new_features_<X_Y>` | all new features | `_new_features` |
| `903_module_changes_<X_Y>.dox.tmpl` | `module_changes_<X_Y>` | all updated and new user modules | `_updated_modules`, `_new_user_modules` |
| `904_bug_fixes_<X_Y>.dox.tmpl` | `bug_fixes_<X_Y>` | all bug fixes | `_bug_fixes` |

`<X_Y>` is the release, such as `3_0`. The deprecated features, the known limitations and the new builtin modules have
no detail page: their lists are short and complete on the main page.

A detail page has `@tableofcontents`, an introduction, and one `@section <page id>_<area>` for each area, such as
`porting_3_0_sql`. In the page of module changes, the area begins with `updated_` or `new_`. The areas of the pages are
listed by `python3 -I doxygen/release-notes-tool.py areas`. An entry goes into the area where a user would look for it:
the one of the function, class or statement that behaves differently, not the one where the fault was. A new area is
only added for several entries that fit nowhere else.

The summary of the release links to its detail pages with `@subpage`, and each subsection that has a detail page begins
with a sentence that links to it (`@ref`). A detail page is listed in `QORE_DOX_TMPL_SRC` in `CMakeLists.txt`.

A release needs detail pages only when its entries exceed the limits of the main page. A small release, such as a
bugfix release, keeps all of its entries on the main page. When a release outgrows the limits, create the page that the
checker names, and move the entries there.

## Structure of the main page

Each release is one `@section`, newest first. Its content is, in this order and with nothing else:

1. `@par Release Summary`: one paragraph, or a `@parblock ... @endparblock` for a major release (themes and
   headline-level highlights only, each one line, linking to the subsection entry or reference page).
2. The subsections that the release needs, in this order, with these ids (`<section>` is the section id, such as
   `qore_3_0_0`):

| Subsection id | Title | Content |
|---|---|---|
| `<section>_compatibility` | Changes That Can Affect Backwards-Compatibility | changes to released behavior that can break existing code |
| `<section>_new_features` | New Features in Qore | new language, runtime, API and tool features |
| `<section>_deprecated` | Deprecated Features | features deprecated in this release |
| `<section>_known_limitations` | Known Limitations | limitations of the release |
| `<section>_updated_modules` | Updated Modules | changes to modules released before, one bullet per module |
| `<section>_new_builtin_modules` | New Builtin Modules | new binary modules built with Qore |
| `<section>_new_user_modules` | New User Modules | new modules in `qlib/` |
| `<section>_bug_fixes` | Bug Fixes in Qore | fixes to released behavior |

Every entry, on the main page and on a detail page, is one of:

- a bullet (`- ...`), with continuation lines and nested bullets indented further; this is the form of the
  updated-module, new-module and bug-fix entries;
- a `@par Title` block, used for the compatibility and new-feature entries: a single paragraph after the title, or
  `@parblock ... @endparblock` for more than one paragraph, a list or code. Doxygen ends a `@par` at the first blank
  line, so a second paragraph without `@parblock` is detached from its title. An `@anchor` may precede the `@par`.

An entry is a summary: usually one sentence that says what changed and links (`@ref`) to the reference
documentation, which holds the full description; a list item or paragraph has at most four lines. A major release
has hundreds of entries, so a minor or esoteric change gets one line, related changes are grouped in one entry, and
an updated module gets at most a few one-line highlights and a link to the module's own release notes, which list
all of its changes. Long explanations, examples beyond a short one and design rationale belong in the
reference documentation (`doxygen/lang/*.dox.tmpl`, the API documentation in `lib/*.qpp` and `qlib/`), not here.

An entry is never written directly after the `@section` line of a release or after its summary: text there is outside
every subsection and breaks the structure and the table of contents of the page.

An `@ref` shows the title of its target only if the target is a page, section or subsection of the language manual. An
`@anchor` has no title, and a page or section of a module, a class or a method belongs to another manual or has a long
name: without a text, the reader sees the id. Give such a reference a text in quotes, such as
`@ref cancel_scopes "Cancellation Scopes"`. `python3 -I doxygen/release-notes-tool.py texts` adds the texts that it can
find (titles of module sections, names of classes and methods, and texts that other references to the target have).

## Editorial policy

The notes of a release describe what changed relative to the previous *release*, from the point of view of a user of
that release:

- A fix or change to functionality that no release has shipped (added during the current development cycle) is not
  an entry. The functionality's own entry, if any, may be edited to describe its final state, and its reference
  documentation describes its behavior.
- An entry does not describe development history ("no longer", "previously") of unreleased functionality.
- A change to a released module also goes into that module's own release notes (the `@page` of its release history
  in its `.qm` file or `modules/<module>/docs/release-notes.dox.tmpl`).
- Security behaviour changes (for example, new sandboxing/parse-option enforcement, tightened access control, or a
  fail-closed default) follow these versioning and release-note rules (see `doxygen/lang/120_modules.dox.tmpl`,
  `@section module_security_versioning`):
  - **Component:** bump the owning module's **minor** version so callers can floor on `%requires <Module> >= <version>`.
  - **Relative to `origin/develop`:** a version already on `develop` counts as published, so a further security
    behaviour change bumps the minor version again (for example, `ConnectionProvider` `3.2` is on `develop`, so the
    next security change bumps it to `3.3`).  Only a version bumped in a batch that has not yet merged to `develop`
    absorbs further changes: a later security or behaviour change in the same cycle, before the merge, adds its
    release-note line to that same version section and does not bump again.
  - **Bundled binary modules (`modules/*`):** their version tracks Qore's top-level `VERSION` rather than being bumped
    independently; add the entry under the current Qore version section in `modules/<module>/docs/release-notes.dox.tmpl`
    (or `.doxygen.tmpl` where used).
  - **Release notes:** always add a module release-note entry under the new version; add a language release-notes
    (`_updated_modules`) entry **only** when released behaviour changes (unreleased functionality gets no language
    release-notes entry).
  - **Enforcement:** no automated checker enforces this rule; it is enforced in code review.

## Checker

`doxygen/check-release-notes.py` checks the main page and the detail pages beside it. For the main page:

- every release section begins with `@par Release Summary`, and nothing follows the summary before the first
  subsection (all sections);
- from Qore 3.0.0 on, the subsections are the standard ones above, in the standard order, each at most once, and
  every paragraph in them is a bullet or a `@par` block, except for the first one, which links to the detail page if
  there is one (sections of older releases keep their historical subsection ids);
- from Qore 3.0.0 on, the limits of the main page: 3,000 words for a release, 20 compatibility entries, 25 new
  features, 15 updated, 15 new builtin and 15 new user modules, 10 deprecated features, 10 known limitations, and 10 bug
  fixes (40 if the release has no page of bug fixes). The message names the page that the entries belong on.

For the detail pages: the page id matches the file name, the page has a table of contents, every section has an id that
begins with the page id, a title and at least one entry, every entry is a bullet or a `@par` block in a section, and no
entry is there twice.

For both, from Qore 3.0.0 on:

- an `@ref` without a text is an error unless its target is a page, section or subsection of the language manual;
- no list item (without its nested items) or paragraph, including those of the release summary,
  is longer than four lines;
- every `@parblock`, `@code`, `@verbatim`, `@htmlonly`, `@dot` and `@msc` in a subsection, section or summary is
  closed in it;
- no `\c "..."` literal contains a `\r`, `\n` or `\t` escape, which doxygen reads as a line break or an unknown
  command (write `<tt>&quot;\\r\\n&quot;</tt>`), and no `\c` precedes a word starting with `.`, `?`, `(` or `[`,
  which renders an empty code span;
- no line contains a backslash before a double quote (`\\"`): doxygen reads it as an escaped quote, which leaves the
  quotes of the paragraph unbalanced, so that the markup after it (such as `</tt>`) is not processed and the rest of
  the paragraph is rendered in a monospace font.

It runs in the `check-module-release-notes` CI job, after its tests in `examples/test/cmake/test_release_notes.py`,
and in the build as the `check-release-notes` target, which `docs-lang`, `docs-lang-final` and
`docs-lang-final-fast` depend on when CMake finds a Python 3 interpreter. Run it directly with
`python3 -I doxygen/check-release-notes.py`, and check the rendered page with
`cmake --build build --target docs-lang-final-fast` (`build/docs/lang/html/release_notes.html`).

## Moving entries between branches

`doxygen/release-notes-tool.py` puts the entries that another branch adds or changes on the right pages of the current
tree, also when that branch still has them all on the main page. For a merge with a conflict in the release notes:

```
git checkout --ours -- doxygen/lang/900_release_notes.dox.tmpl
python3 -I doxygen/release-notes-tool.py import HEAD MERGE_HEAD
python3 -I doxygen/check-release-notes.py
git add doxygen/lang
```

If the detail pages are in conflict, too, take all of the release-notes files of the current branch first.

- The entries that the other branch added, changed or removed since the merge base are found by their text. White
  space, anchors and the texts of references do not count.
- The area of a new entry comes from rules: a module is known by its name, other entries by their words. An entry whose
  area is not clear is an error that lists the areas. Name the area with `--area "<area>: <start of the entry>"`, or
  give a file with such lines with `--map`.
- An entry that both branches changed is an error. Edit it by hand, and name it with `--done "<start of the entry>"`.
  Different nested bullets of one entry are merged. A removal needs `--remove`.
- The highlights of the main page are not changed, except in the subsections without a detail page.
- An error changes no file, and a repeated import adds nothing twice. `--dry-run` only shows the changes.

`release-notes-tool.py compare <old> <new>` lists the entries that are missing, new or repeated in a revision;
`WORKTREE` stands for the current tree. The tests are in `examples/test/cmake/test_release_notes_tool.py`.
