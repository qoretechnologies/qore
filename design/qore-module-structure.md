# Qore Module Structure and Conventions

This document clarifies how Qore user modules are structured in this repository.
Follow these rules to avoid load and documentation issues.

Build standalone AOT modules as the build-tree owner with `cmake --build build` before installing them.
Their generated install target installs the existing artifacts, so installing under another account leaves
the compiler stamp and module builds to their owner. An external project that wants its install target to
build first can configure with `-DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=OFF`.

External module documentation uses the SDK's `share/qore/qore.tag` language index,
installed when Qore's documentation has been built before installation. This index
does not require the complete language HTML documentation. The exported CMake helpers
preserve each module's `TAGFILES` and add the language index when it exists. Set
`QORE_DOXYGEN_TAGFILE` and `QORE_DOXYGEN_TAG_URL` before `find_package(Qore)` to use
another index or an offline HTML location, for example:

```cmake
set(QORE_DOXYGEN_TAGFILE "/opt/qore/share/qore/qore.tag")
set(QORE_DOXYGEN_TAG_URL "file:///opt/qore/share/doc/qore/lang/html")
find_package(Qore REQUIRED)
```

The Doxygen image search includes a module's `doxygen/` and `docs/` directories only
when they exist. An SDK built without documentation remains usable for compilation.
Shared HTML headers, stylesheets, icons, and logos are resolved beside the SDK's
installed `Doxyfile.in`. They do not use the external module's
`CMAKE_INSTALL_PREFIX`, so a module installed under `/opt/my-module` can build docs
with a Qore SDK installed under `/usr`, including custom data directories and
paths containing spaces. Keep these assets together when relocating the template.

Bundled and external native module indexes are installed in `share/qore/module-tags`
when their documentation has been built before installation. The data directory
defaults to `share` under the module's install prefix even when the external project
does not include `GNUInstallDirs`. `CMAKE_INSTALL_DATADIR` overrides it; relative
values honor `cmake --install --prefix`, and both relative and absolute values
support `DESTDIR` staging. Projects defining only `CMAKE_INSTALL_FULL_DATADIR`
retain that absolute destination. Select the modules whose API documentation you
reference before configuring your documentation:

```cmake
set(QORE_DOXYGEN_MODULES DataProvider reflection json yaml)
find_package(Qore REQUIRED)
```

`QORE_DOXYGEN_MODULE_TAG_DIR` overrides the index directory and
`QORE_DOXYGEN_MODULE_URL` overrides the base HTML URL (the helper appends
`/<module>/html`). Indexes that were not built are omitted. The default URL is
`https://docs.qore.org/current/modules`; installed indexes keep builds offline.

## Module Layout

There are two supported layouts. Choose one and keep it consistent.

### 1) Directory Modules (preferred for multi-file modules)

Use when a module has multiple implementation files or assets.

Layout:

- `qlib/<ModuleName>/`
  - `<ModuleName>.qm`
  - `*.qc`, `*.qpp`, assets, schemas

Examples:

- `qlib/ConnectionProvider/ConnectionProvider.qm`
- `qlib/AsyncApiDataProvider/AsyncApiDataProvider.qm`

Rules:

- The `.qm` file must live inside the module directory.
- The loader parses the `.qm` file first, then sibling `.qc` and `.ql` files in
  bytewise filename order. This keeps declaration order, class signatures, and AOT
  metadata independent of filesystem enumeration and file creation order.
- Do not place a second `.qm` for the same module at `qlib/<ModuleName>.qm`.
- Register the module once in `CMakeLists.txt` using the directory path (no `.qm`
  suffix):
  - `qore_user_module("qlib/<ModuleName>")`
- **Any arguments after the module path are extra resource files, not
  dependencies.** They are passed to `qdx` as `--extra-files` so the
  documentation build knows about assets that are not `.qm`/`.qc` sources —
  logo SVGs, AsyncAPI YAMLs, and the like:
  - `qore_user_module("qlib/<ModuleName>" "<modulename>-logo.svg")`
- Multiple extra files are separated by semicolons, and each is resolved
  relative to the module's own source directory (`qdx` is invoked with
  `--extra-prefix <module_src_dir>/`), so a `../..`-relative path reaches
  assets outside `qlib/`:
  - `qore_user_module("qlib/FileDataProvider" "file-logo-white.svg;file-logo-black.svg")`
  - `qore_user_module("qlib/SqlUtil" "../../doxygen/SqlUtil-Full.svg")`
- **Module dependencies are never declared here.** Build-order and doc-target
  edges are derived automatically from each module's own `%requires` directives
  by `QORE_FINALIZE_USER_MODULE_DEPENDENCIES()`, which runs after every module
  target exists. `%requires` in the `.qm` is the single source of truth, so a
  module may `%requires` a sibling declared later in `CMakeLists.txt` with no
  ordering concern.
- That single call is all that is required. `qore_user_module()` automatically:
  - installs every `*.qm`, `*.qc`, `*.yaml`, `*.json`, `*.svg`, and `*.proto` file under
    the module directory into the installed module subdirectory on
    `make install` — this is a glob over the directory and is independent of the
    extra-files arguments, which affect documentation only, and
  - creates the `docs-<ModuleName>` documentation target, wires it into the
    top-level `docs` target, and registers the module in `QORE_USER_MODULE_NAMES`
    for cross-reference tag files.
- There are **no** separate doc-list or asset-packaging variables to maintain in
  this CMake build. The autotools-era `DOX_SRC_SPLIT_MODULES` / `DOX_SPLIT_MODULES`
  lists and `dist_<ModuleName>_modver_DATA = $(wildcard ...)` rules do not exist
  here and must not be added. If a module ships asset types other than
  `*.qm`/`*.qc`/`*.yaml`/`*.json`/`*.svg`/`*.proto`, extend the install glob in the
  `QORE_USER_MODULE` macro in `cmake/QoreMacros.cmake`.
  With `QORE_BUILD_AOT_MODULES=ON` (the default) the same macro also AOT-compiles the
  module to a `.qmod` via `qcc`. Projects that drive `qcc` compilation/linking directly
  (pre-compiled `.qo` objects, C/C++ hosts) use the lower-level AOT build macros
  (`qore_qcc_compile_objects`, `qore_qcc_link_objects`, `qore_qcc_script_aggregate`, and
  helpers) also in `cmake/QoreMacros.cmake` — documented under "AOT Module-Build Macros"
  in the CMake API guide (`doxygen/lib/90_cmake.doxygen`).

### Documentation generation order and source translation

In the Qore build, both bundled binary module and user module documentation depend on `docs-lang`.
This initial pass writes the core tag file before any module reads it; `docs-lang-final` then imports
completed module tags. These dependencies apply to individual module documentation targets as well as
full builds, so parallel generation cannot read a stale or partially rewritten core tag file.

A user module imports the transitive tag files it needs to resolve inherited members, signature types,
and documentation-only references. After Doxygen renders its pages, the Python documentation helper
removes search results from sibling modules with no links in its content pages or diagrams
(#6376). Generated listings such as the namespace index can include every imported namespace and do not
contribute links to this selection. The module's own symbols, language symbols, and all symbols from linked
modules remain searchable.

Qdx retains parameter declarations when an abstract method is represented by the tree-sitter grammar
as a member declaration with constructor arguments. The CST translator normalizes these arguments to
ordinary parameter nodes, including their defaults, for both code formatting and documentation.
Interior comment openers in documentation prose (for example MIME wildcards) are HTML-encoded on
output so Doxygen renders their text without interpreting them as nested C++ comments.

### Source-Owned Native Catalogs

Provider presentation catalogs belong to the module that registers the app or
action contribution. Directory modules store them below
`qlib/<ModuleName>/i18n`; flat modules use `qlib/<ModuleName>.i18n`. The module
registration macros install each locale as the owner-qualified fragment
`<catalog-root>/<domain>/<locale>/<ModuleName>.json`, so several modules can
contribute disjoint messages to the same app domain without overwriting one
another. Contributions with the same locale and message identity must be
structurally identical; provider presentation rejects conflicting owner fragments
instead of selecting text by catalog search-path or filename order.

Connection producers prepare their scheme constants with `connection_scheme_presentation()` before other schemes
reuse them. Each presentation field carries its defining owner's domain, stable message ID, explicit source locale,
and exact source text. Unchanged inherited fields keep those references, including when a consumer changes a technical
default; replacing text assigns that field to the consumer. Scheme aliases share one identity, and static setup
messages declare a literal `presentation_id`. Extraction emits each reference in its defining owner's connection
domain, while app-specific connection overrides use the app domain. This lets HTTP, REST, and external module
consumers reuse the same translations without copying their base catalogs.

Provider catalog loading uses `DataProviderPresentation::MaxCatalogFileBytes` (64 MiB) consistently in extraction,
validation, and projection. Large static schemas can exceed the general-purpose native i18n loader's 16 MiB default;
the provider limit remains explicit and bounded.

Catalog source extraction follows the complete reachable option-type graph. Existing flat action-option IDs are
stable. First-layer nested fields are option scoped (and union-branch qualified); deeper reusable types use stable
app/action/option/occurrence/type/field identities whose occurrence contains its canonical technical field path and
any union context above it. The type segment includes an explicit producer schema path when available and a
label-independent digest of immediate technical field/type shape. Repeated paths to the same concrete type object are
visited once per action/option, while distinct objects
claiming the same stable identity are compared for source conflicts; catalog size therefore remains proportional to
distinct type metadata rather than paths through a shared schema DAG. Every committed translation locale must have
exact root ID/source parity. Run the repository source-tree check
with `--require-standard-locales --require-complete-locales` after regenerating catalogs; source-language fallback is
runtime resilience, not release qualification. See
[data-provider-discovery-qualification.md](data-provider-discovery-qualification.md).

For release qualification, install modules and catalogs into an empty prefix and run discovery without any source
module path. This catches missing installed catalog fragments and dependencies that an in-tree path would mask.

Projects that consume Qore's CMake API but keep modules outside `qlib/` call
`QORE_INSTALL_USER_MODULE_CATALOGS(<ModuleName> <catalog-source-dir>
<install-component> <catalog-install-root>)` explicitly. The source directory,
component, and install-root arguments are optional; omitting them preserves the
standard Qore layout and component. A downstream project installed under its
own prefix passes a relative install root so CMake resolves the catalogs below
that project's `CMAKE_INSTALL_PREFIX` rather than Qore's installation prefix.
Do not install the source `i18n/` directory inside the runtime module directory:
the native i18n search path resolves the owner-qualified installed fragments.

### 2) Single-File Modules (for small modules)

Use when a module is defined in a single `.qm` file.

Layout:

- `qlib/<ModuleName>.qm`

Rules:

- Register once in `CMakeLists.txt` with the full file path **including** the `.qm`
  suffix:
  - `qore_user_module("qlib/<ModuleName>.qm")`
- As with directory modules, this single call handles installation and
  documentation automatically; there are no doc-list or packaging variables to
  update, and dependencies are derived from the module's own `%requires`
  directives rather than declared in `CMakeLists.txt`.

## Runtime Constant Identity

A forward read commits a delayed source constant before returning its value, including a read from another
constant's initializer. The normal constant initialization pass then reuses the committed value. Aliases, class metadata,
and objects stored inside constant containers therefore share the same instance regardless of declaration
order. This matches compiled modules and allows module initialization to finish recursive type definitions
without leaving consumers attached to a separate placeholder object.

`RuntimeConstantRefNode` commits a delayed dependency through `ConstantEntry::parseCommitRuntimeInit()` before
returning its value. The existing in-progress guard rejects indirect value cycles; dependency exceptions are
returned to the enclosing initializer's exception sink. The original initializer expression remains available
for AOT compilation, so load-dependent constants still initialize separately when a compiled module is loaded.
`runtime-constant-identity.qtest` covers aliases, nested containers, class metadata, helper-function reads,
initialization failures, and indirect cycles.

## Documentation and Dependencies

- Documentation tag inputs follow the complete reachable `%requires` graph, including in-tree binary modules.
  A tag file does not reexport the symbols of its own dependencies, so direct dependency tags alone are insufficient.
  The configure pass memoizes each module dependency list and visits shared/cyclic dependencies once per consumer.
- Keep generated documentation links relocatable. Tag input files can use absolute build paths, but their HTML
  destinations must be relative to the consumer. References to optional modules or downstream consumers use explicit
  links to their module pages; do not add a runtime dependency solely to resolve a documentation link.
- Use code formatting for implementation-only symbols and parameter values, and qualify public symbol references
  with their actual namespace. The native library docs intentionally exclude `include/qore/intern`.
- Keep dependencies visible in the module `.qm` file:
  - Use `%requires` for hard deps.
  - Use `%try-module` only for optional deps.
- Avoid circular load paths where possible; move optional services into a separate module.
- `qjar` generates each user module in a scratch `Program`. User-module dependencies retain an owning `Program`, but
  binary dependencies do not; therefore `qjar` imports the binary modules loaded by the target's dependency graph
  before generating signatures. Keep this import step when changing documentation generation, or a non-reexported
  native type can be emitted once as canonical `qoremod.<module>.*` and again as legacy `qore.<namespace>.*`, causing
  `NoClassDefFoundError` or distinct JVM class identities. The `AOTNestedConstantRef.qtest` regression covers this
  boundary with a user module whose public method returns a non-reexported i18n binary-module class.

## Module Documentation

### Intro Section Naming Convention

Every module's `@mainpage` must start with a section using the naming convention
`@section <lowercasemodname>intro <ModuleName> Module Introduction`, where the section
ID is the module name in all lowercase concatenated with `intro` (no underscores, no
hyphens).

Examples:
- `@section swaggerintro Swagger Module Introduction`
- `@section httpserverintro HttpServer Module Introduction`
- `@section dataproviderintro DataProvider Module Introduction`
- `@section ncursesuiintro NcursesUi Module Introduction`

This convention enables cross-referencing via `@ref <modname>intro "display text"` from
other documentation. In the qore lang docs, these section IDs are referenced from the
module list in `doxygen/lang/120_modules.dox.tmpl` and release notes.

For an in-tree qlib module that documents an API from a module it does not load,
set `QORE_DOC_EXTRA_MODULES_<ModuleName>` before its `qore_user_module()` call.
The list adds a final rendering pass after the referenced modules have generated
their tags, without introducing runtime or AOT dependencies. Reciprocal
documentation links do not add cycles to the initial tag-generation graph.
Both passes use wrappers around the configuration regenerated by qdx at build time, so a clean
configure needs no generated Doxyfile. The final pass preserves the initial tag file.

Generated module and class inputs live in `doxygen/qlib/<ModuleName>/`. The
module directory is required: separate modules may contain the same `.qc` basename,
and their generated inputs must remain independent through the final render pass.

### Doxygen Code Block Language Tags

When embedding Qore source in doxygen `@code` blocks, always use `@code{.py}`:

```
@code{.py}
%modern
%requires openldap
LdapClient ldap("ldap://localhost");
# ...
@endcode
```

**Reason:** Doxygen has no `qore` language highlighter, so `@code{.qore}` produces no
highlighting at all and bare `@code` falls back to plain text. Python's highlighter
handles Qore's `#`-prefixed line comments correctly and is a close enough match for the
rest of the syntax (curly braces, string literals, function definitions, `%`-prefixed
parse directives) to render readably.

This rule applies to every file where doxygen processes `@code` blocks containing Qore
source: `.dox`, `.dox.tmpl`, `.doxygen.tmpl`, `.qpp`, `.qm`, `.qc`, and class header
comments in `.h` / `.cpp`. When touching a file that still has bare `@code` or
`@code{.qore}` Qore blocks, prefer fixing them in the same pass.

### Multi-Page Documentation Layout

For any non-trivial module, the `@mainpage` should act as a concise index rather than a
single page holding every example, helper-module description, and release-note entry.
Once the mainpage template grows past roughly 200 lines — or once it visibly contains
more than one "type" of content — split it into topical subpages.

**Recommended split for a typical module:**

| File                          | Content                                                     |
|-------------------------------|-------------------------------------------------------------|
| `mainpage.doxygen.tmpl`       | Intro, key-capabilities bullet list, operations/API overview table, `@subpage` navigation index, user-modules one-liner list, quick links, installation caveats |
| `getting-started.doxygen.tmpl`| Prerequisites, minimal "hello world" walkthrough, pointers to the cookbook and feature guides |
| `cookbook.doxygen.tmpl`       | Complete typed examples for every operation the module exposes |
| `<feature>-guide.doxygen.tmpl`| One page per major feature that needs more than a cookbook entry — reference tables, decision guides, hardening recommendations (e.g. `sasl-guide.doxygen.tmpl`, `authentication.doxygen.tmpl`, `sftp-backends.doxygen.tmpl`) |
| `helper-modules.doxygen.tmpl` | Each user sub-module with its own section and code example   |
| `release-notes.doxygen.tmpl`  | Full version history in reverse-chronological order         |

**Rules:**

- The mainpage must keep the intro section (`@section <lowercasemodname>intro`) per
  the naming convention above — it is the required landing section and external doc
  builds reference it.
- Each subpage is a doxygen page declared with `@page <pageid> <Title>` where
  `<pageid>` starts with the module name in lowercase (e.g. `openldapgettingstarted`,
  `openldapsaslguide`). Anchors on subpages use `@section <pageid><anchor>` so the
  rendered URLs stay stable.
- The mainpage links subpages via `@subpage` (not `@ref`) so they appear in the
  doxygen tree navigation; subpages link peers via `@ref`.
- Doxygen configurations set `EXTERNAL_PAGES = NO` and `EXTERNAL_GROUPS = NO`.
  Imported tag files resolve explicit cross-references, but their pages and groups
  do not belong in the current module's sidebar or indexes. This also prevents
  development-only Qore pages from appearing as broken published-documentation links.
- Group guide links into a compact documentation list, with short descriptions
  where they help readers choose a page. Do not create a separate large section
  heading followed only by a link repeating that heading. Preserve old section
  targets with `@anchor` on the corresponding navigation entry.
- Links to extracted guides, including module release notes, use the guide's `@page`
  identifier. Legacy anchors on mainpage navigation entries preserve bookmarks;
  they are not the destination for new `@ref` links to the guide content.
  Check tracked documentation and API comments with
  `python3 doxygen/check-guide-refs.py . ../module-*`; this catches references
  that Doxygen accepts but renders with an obsolete bookmark as the link label
  and a destination on the navigation page. Regression tests are in
  `examples/test/cmake/test_guide_refs.py`.
- A binary module's mainpage lists its companion qlib modules. Within the documentation
  build, module links use `@ref <lowercasemodulename>intro "ModuleName"`, including
  guides and release notes; do not hardcode `index.html` URLs or substitute a
  helper-page section for the module's introduction. References to particular API
  classes and methods use their qualified symbol names. For independently published
  external modules whose tag indexes are outside the build, use the published HTTPS
  documentation URL with the same `#<lowercasemodulename>intro` fragment. Companion
  modules built together always use tag references and the two-phase build below.
- Module Doxygen configurations set `MARKDOWN_SUPPORT = NO`. Use HTML anchors for external
  website links, `<tt>code</tt>` (or `\c` for a single token) for inline code, and `<b>text</b>`
  for emphasis. Markdown links, backticks, fenced blocks, and `**bold**` otherwise remain visible in the
  generated page, often without warnings. Put literal Markdown examples inside `<tt>` or
  `@code` blocks. Runtime DataProvider `desc` strings still use Markdown; this rule applies
  to Doxygen documentation comments, not application descriptions.
  Run `python3 doxygen/check-rendered-refs.py <documentation-root>...` after building to catch
  raw references and Markdown markup throughout the rendered pages, including subpages.
- Never write an unpaired backtick in a documentation comment, also not in `<tt>` or after `\c`: name the
  character in words. Doxygen takes it for the start of a code span even with `MARKDOWN_SUPPORT = NO`, reads over
  the end of the comment looking for its end, and drops the documented class or method with only a warning.
  `python3 doxygen/check-rendered-refs.py --sources <source file>...` finds them (in the
  `check-module-release-notes` CI job for all sources), and with `--doxyfile <Doxyfile> <html directory>` it fails
  when a class, hashdecl, enum or group of the `*.dox.h` input has no documentation (in the `docs-lang*` targets).
  Doxygen never removes the pages of an earlier run, so the HTML directory must be empty before the run that is
  checked, as the `docs-lang*` targets make it.
- Keep `@ref` and `@subpage` outside `@htmlonly` blocks: Doxygen copies those
  blocks literally, leaving raw commands in the page without a warning. Keep
  quoted reference labels on one physical line for Doxygen 1.9 compatibility.
  For literal backslashes, use `<tt>\\</tt>` (for example `<tt>\\F\\</tt>`)
  instead of a quoted `\c` argument ending in a backslash, which consumes
  the documentation commands up to a later quote; `check-rendered-refs.py --sources`
  reports such places. A quoted `\c` argument is shown as it is written: write
  `\c "#"` and `\c "@"`, as `\c "\#"` is shown with its backslash.
  Paragraph titles (`@par ...`) are also plain text: put references in the body
  below the title.
- Reuse the primary companion `*DataProvider` SVG application icon as the binary
  module's logo immediately below its `<lowercasemodname>intro` heading. Show the
  same app icon in the provider's own intro, typically with `width="96"`, preserving
  its aspect ratio. Companion-module lists stay text-only; do not decorate their
  entries with small app icons. Keep an existing dedicated module logo when there
  is no suitable primary provider. Set `QORE_DOXYGEN_IMAGES` to their source paths before registering
  the binary documentation target. The shared configuration adds image search
  paths and exports the SVGs through `HTML_EXTRA_FILES`, so inline `<img>` links
  work without duplicating the source assets.
- Release notes always live on their own page — they only grow, and nobody visiting
  the mainpage for orientation wants a changelog.
- An initial release has exactly one entry: `- initial release`. Put its feature
  overview in the intro and detailed behavior in the guides or API reference.
  Do not list development fixes, build changes, or documentation changes before
  or within an initial-release entry. This applies to binary and Qore user modules.
- Describe changes from the last released branch (`2.x` for the Qore 3.0 release).
  Fold unreleased development versions into the upcoming release, retaining the
  feature introductions and fixes to previously shipped behavior. Omit fixes,
  optimizations, and documentation corrections to functionality first introduced
  in that same release; those belong in the API documentation and tests, not in
  a release history. Bundled native modules version with Qore.
- Cookbook examples always live on their own page — examples dwarf the index content.
- A major feature warrants its own guide page when it has **non-example** content
  (reference tables, decision guides, operational recommendations, caveats) — not
  just additional code samples. Pure code samples belong in the cookbook.
- Wire every `.doxygen.tmpl` file into `CMakeLists.txt` via `QORE_DOX_TMPL_SRC`, the
  same list passed to `qore_wrap_dox()`. Missing files silently skip processing.

**Reference implementations:**

- `module-ssh/docs/` — eight-subpage layout (getting-started, authentication, cookbook,
  sftp-backends, ssh-key-management, typed-contracts, binary-typed-symbols,
  release-notes) with a 66-line index mainpage
- `module-openldap/docs/` — six-subpage layout (getting-started, cookbook, sasl-guide,
  helper-modules, release-notes) with a 106-line index mainpage

### Two-Phase Doc Build for External Modules with User Sub-Modules

When an external binary module includes user sub-modules (e.g., `krb5` includes
`Krb5Util`, `ncurses` includes `NcursesUi` and `NcursesReplUi`), the binary module
docs must be built in two passes so that the binary module's mainpage can `@ref`
into user module symbols:

1. **Initial pass** (`docs-module`): generates the binary module's tag file (e.g.,
   `krb5.tag`) with `WARN_IF_DOC_ERROR = NO` while reverse references are unavailable.
2. **User module builds** (`docs-<UserModuleName>`): each generates its own tag
   file, referencing the binary module's tag file for cross-references back to
   binary module symbols.
3. **Final passes** (`docs-module-final` and `docs-<UserModuleName>-final`): rebuild
   both the binary and user module pages with all sibling tag files, enabling
   links in either direction, including between user modules. Every final target
   depends on every initial target. Final passes disable `GENERATE_TAGFILE` so
   concurrent readers see complete, immutable indexes.

Bundled Qore binary modules use `qore_bundled_module_two_phase_docs()` after all
native and qlib documentation targets are registered. A native module's final
pass imports only the indexes listed in `QORE_DOC_REFERENCE_MODULES_<module>` (set
in `CMakeLists.txt`: the user modules that link to the module's pages and the
modules its pages `@ref`), because Doxygen copies every symbol of every imported
tag file into the importing module's search data (about 38 MB per module when all
were imported, #6350). A missing entry fails the module's final pass: the pass
writes its Doxygen warnings to `modules/<module>/doc-final-warnings.log`, and
`doxygen/check-module-doc-references.py` prints them and fails on an unresolved
reference to a symbol or page that the tag file of a module outside the list
defines, naming the module to add (#6367); an unresolved reference that no module
defines stays a warning. Do not import every index. A name that is neither a bundled module nor a user module fails configure. The language final pass also
keeps its initial tag file unchanged.

#### Preferred: `qore_binary_module_two_phase_docs()` macro

The final pass appends user-module indexes to the existing `TAGFILES`, preserving
language and caller-provided cross-references. Index paths are quoted so build
directories containing spaces remain supported.

The helper copies the Doxyfile with `configure_file(COPYONLY)` so literal Doxygen
substitutions survive and external modules can configure on CMake versions before
3.21. Verify the exported helper with
`python3 examples/test/cmake/test_two_phase_docs.py -v`; set `CMAKE_EXECUTABLE` to
exercise an older CMake executable. The test covers reconfiguration, dependency
targets, disabled documentation and missing dependency diagnostics.

After building, check rendered guide and class pages as well as mainpages:
`python3 doxygen/check-rendered-refs.py build/docs ../module-zip/build/docs`.
The checker follows composed-documentation symlinks and rejects unprocessed link
commands with display labels, qualified symbols, or module intro targets outside
literal examples. Doxygen warnings alone do not catch raw HTML and quote parsing
errors. Run its regression tests with
`python3 examples/test/cmake/test_rendered_doc_refs.py -v`; `DOXYGEN_EXECUTABLE`
selects the Doxygen version for its rendering integration test.

A module logo in the documentation has a fixed size in pixels, never a size relative to the page (a
`style="width:40%"` logo grows with the browser window): a square logo, or one up to 2:1, has `width="96"`, and a
wider wordmark `height="48"`, so that its text stays readable, as in
`<img src="example-logo.svg" width="96" alt="Example logo"/>`.

Check mainpage layout and logo placement with
`python3 doxygen/check-module-mainpage.py --logo amqp-logo.svg ../module-amqp/build/docs/amqp/html/index.html`.
This rejects heading/single-link pairs and verifies that the exported logo appears
inside the intro section with a standard size; `--sources` checks the size of every logo (an image whose source or
alternative text names a logo) in documentation sources, which the `check-module-release-notes` CI job runs for
`qlib/` and `modules/`. Its rendering tests are in
`examples/test/cmake/test_module_mainpage_layout.py`.

Check release-note source templates and user modules with
`python3 doxygen/check-module-release-notes.py modules/json/docs/release-notes.dox.tmpl qlib/AvroUtil.qm`.
This rejects extra content in initial-release entries and unversioned bullets
before a release page's first section. Its regression tests are in
`examples/test/cmake/test_module_release_notes.py`.

External modules should use the `qore_binary_module_two_phase_docs()` macro from
`QoreMacros.cmake`. It handles all three phases, including the correct relative
paths for tag files (a subtle point — see below), and replaces ~25 lines of
duplicated inline CMake with a single call:

```cmake
qore_external_binary_module(${module_name} ${PROJECT_VERSION} ${LINK_FLAGS})
qore_external_user_module("qlib/Krb5Util" "")

if (DOXYGEN_FOUND)
    qore_wrap_dox(QORE_DOX_SRC ${QORE_DOX_TMPL_SRC})
    add_custom_target(QORE_MOD_DOX_FILES DEPENDS ${QORE_DOX_SRC})
    add_dependencies(docs-module QORE_MOD_DOX_FILES)

    # Two-phase doc build so the binary module's mainpage can @ref into user modules
    qore_binary_module_two_phase_docs(${module_name} "Krb5Util")
endif()
```

With multiple user sub-modules, pass a semicolon-separated list:

```cmake
qore_binary_module_two_phase_docs(ncurses "NcursesUi;NcursesReplUi")
```

The macro must be called **after** `qore_external_binary_module()` and all
`qore_external_user_module()` calls for the sub-modules, because it reads the
binary-module Doxyfile that the former generates and adds dependencies on the
`docs-<UserModuleName>` targets that the latter register.

External user-module documentation includes generated headers for `.qm` and `.qc`
sources. Packaged SVG, YAML, JSON and protocol resources are installed alongside
the module, but are not Qdx source inputs and do not produce `.dox.h` files.

A split-dir module's **resource subdirectories** - every subdirectory of
`qlib/<Module>/` that contains no `.qm`/`.qc` sources, except `jar/` and `i18n/`,
which have their own rules - hold data the module reads relative to
`get_script_dir()` (for example `schemas/`).  `QORE_USER_MODULE_RESOURCE_DIRS()`
in `cmake/QoreMacros.cmake` selects them, and the user-module macros:

- install each one beside the module's sources in `QORE_USER_MODULES_DIR/<Module>/`;
- link it beside the AOT `.qmod` in the build tree (`qlib-qmod/<Module>/`), or copy
  it on Windows, so `get_script_dir()` resolves as it does for the sources;
- at install time, make it available beside the installed `.qmod` as a relative
  symbolic link to the copy installed beside the sources, like `jar/`, or copy it
  when that copy is not installed (a qmod-only component install) or on Windows.

A module therefore needs no install rule of its own for such data.

#### Relative-path gotcha in `TAGFILES`

The binary module's HTML output is at `${CMAKE_BINARY_DIR}/docs/${binary}/html/`
and each user module's HTML is at `${CMAKE_BINARY_DIR}/docs/${usermod}/html/`.
From the binary module's HTML pages, the correct relative path to a user module
is therefore **`../../${usermod}/html`** (two `..` levels — one to escape the
`html/` subdirectory, another to escape the binary module's own
`docs/${binary}/` parent back to the shared `docs/` root).

Earlier inline implementations of this pattern used a single `..` level and
produced broken cross-module links that resolved to a non-existent
`docs/${binary}/${usermod}/html/` path. The `qore_binary_module_two_phase_docs()`
macro fixes this in one place; always prefer the macro over a bespoke inline
implementation.

#### Reference implementations

- `cmake/QoreMacros.cmake` — `QORE_BINARY_MODULE_TWO_PHASE_DOCS` macro
- `module-krb5/CMakeLists.txt` — single-user-sub-module usage
- `qore/CMakeLists.txt` — qore lang docs two-phase build (search for
  `docs-lang-final`); this predates the macro and uses its own inline pattern
  tailored to the lang-docs layout

## Binary Module Namespace Registration

Binary modules (C++ `.qmod` files) register their namespaces in the `ns_init` callback, which
receives two namespace pointers:
- `rns` — the root namespace (`::`)
- `qns` — the Qore namespace (`::Qore`)

### Namespace naming convention

The `QoreNamespace` constructor argument must include the **full path** from the parent namespace
where it will be added. When adding to `qns`, include the `Qore::` prefix:

```cpp
// CORRECT: full path matches where the namespace is added
QoreNamespace MLNS("Qore::ML");

static void ml_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(MLNS.copy());
}
```

```cpp
// WRONG: missing Qore:: prefix causes getPathName() to return incomplete paths
QoreNamespace MLNS("ML");  // DO NOT do this
```

When the namespace name doesn't include the full path, `Class::getPathName()` in the reflection API
returns an incomplete path (e.g., `ML::DBSCAN` instead of `Qore::ML::DBSCAN`). This breaks:
- `qjar` JNI bytecode generation (uses `'::' + cls.getPathName()` for class resolution)
- Any code that relies on `getPathName()` for absolute namespace lookups

### QPP `ns=` attribute must match

The `ns=` attribute in `qclass` declarations must match the full namespace path:

```cpp
// If namespace is Qore::ML, use ns=Qore::ML
qclass DBSCAN [arg=QoreDBSCAN* dbscan; ns=Qore::ML; flags=final];
```

See `design/qpp-development.md` for more details on the `ns=` attribute.

### Examples from existing modules

| Module     | QoreNamespace constructor  | `ns=` in qpp        | Added to |
|------------|---------------------------|----------------------|----------|
| reflection | `"Qore::Reflection"`      | `Qore::Reflection`   | `qns`    |
| logger     | `"Qore::Logger"`          | `Qore::Logger`       | `qns`    |
| ml         | `"Qore::ML"`              | `Qore::ML`           | `qns`    |
| linenoise  | (user module pattern)     | `Qore::Linenoise`    | `qns`    |

## Binary Module Build Dependencies and Feature Detection

### Match declared dependencies to actual usage

`CMakeLists.txt` must honestly describe what the module needs to build. It is a bug
for CMake to declare a dependency "optional" when the source unconditionally includes
its headers or uses its macros — users on minimal systems will get a compile error
instead of the intended "feature disabled" fallback, and the `HAVE_*` flag becomes a
lie.

**Example of the anti-pattern (from `module-openldap` before the 2.0 cleanup):**

```cmake
# Find Cyrus SASL (optional, for SASL authentication support)
find_path(SASL2_INCLUDE_DIR sasl/sasl.h)
if(SASL2_INCLUDE_DIR AND SASL2_LIBRARY)
    set(HAVE_SASL2 TRUE)
endif()
```

…while `openldap-module.h` unconditionally did `#include <sasl/sasl.h>`. The `HAVE_SASL2`
flag never actually gated anything — builds silently failed on systems without libsasl2.

**Correct:** when the code hard-depends on a library, make the CMake check `FATAL_ERROR`
on miss. When the code truly is optional, gate every include and every usage with the
corresponding `HAVE_*` flag via `config.h`.

### Optional C library features: configure-time probe + always-exported constants

When a C library adds an API in a newer version (e.g. OpenLDAP 2.6 added
`LDAP_OPT_X_SASL_CBINDING`) and you want the module to build against older versions
too, the pattern used across the Qore codebase is:

**1. Probe in `CMakeLists.txt` with `check_symbol_exists()`:**

```cmake
include(CheckSymbolExists)
set(_saved_cmake_required_includes "${CMAKE_REQUIRED_INCLUDES}")
list(APPEND CMAKE_REQUIRED_INCLUDES ${LIBRARY_INCLUDE_DIR})
check_symbol_exists(LDAP_OPT_X_SASL_CBINDING "ldap.h" HAVE_LDAP_SASL_CBINDING)
set(CMAKE_REQUIRED_INCLUDES "${_saved_cmake_required_includes}")
```

**2. Propagate to `config.h` via `cmake/config.h.cmake`:**

```
#cmakedefine HAVE_LDAP_SASL_CBINDING
```

**3. In `.qpp` files exporting related constants, use `#ifndef` sentinel fallbacks so
the constant is always defined:**

```cpp
// OpenLDAP < 2.6 does not define these; fall back to sentinel values so the
// constants are always exported. Attempting to use them on an unsupported library
// yields a clear runtime error from the method that consumes them.
#ifndef LDAP_OPT_X_SASL_CBINDING_NONE
#define LDAP_OPT_X_SASL_CBINDING_NONE -1
#endif

const LDAP_SASL_CBINDING_NONE = LDAP_OPT_X_SASL_CBINDING_NONE;
```

This matches the established pattern in `lib/qc_errno.qpp` where every `errno` constant
is exported regardless of whether the target platform defines it.

**4. Gate runtime behavior with `#ifdef HAVE_*` in the C++ implementation:**

```cpp
DLLLOCAL static bool parseOption(const QoreHashNode& opts, int& value,
        ExceptionSink* xsink) {
    QoreValue v = opts.getKeyValue("channel-binding");
    if (v.isNullOrNothing()) {
        return false;
    }
#ifndef HAVE_LDAP_SASL_CBINDING
    xsink->raiseException("LDAP-SASL-BIND-ERROR",
        "SASL channel binding is not supported by the linked OpenLDAP library; "
        "OpenLDAP 2.6 or later is required");
    return false;
#else
    // ... real parsing ...
#endif
}
```

And the consumer that calls the raw library API:

```cpp
#ifdef HAVE_LDAP_SASL_CBINDING
    if (has_channel_binding && setLdapIntOption("saslBind", "LDAP_OPT_X_SASL_CBINDING",
            LDAP_OPT_X_SASL_CBINDING, channel_binding, xsink)) {
        return -1;
    }
#else
    // The parse helper rejects the option before we get here; suppress unused warnings.
    (void)has_channel_binding;
    (void)channel_binding;
#endif
```

**Why the constants are always exported instead of `#ifdef`-guarded at the QPP level:**
Qore's parser evaluates module constant references at parse time, so if a constant is
conditionally absent, every test or script that references it breaks at parse time even
when it only reads the constant inside a runtime `if`. Sentinel fallback values keep
parse-time references stable; runtime consumers catch sentinel/unsupported attempts
and raise a clear error.

**Rules:**

- Always raise an exception with a message that names the required library version
  (e.g. "OpenLDAP 2.6 or later is required") when a feature is unavailable. Silent
  no-ops are never acceptable.
- Emit a `message(STATUS ...)` line in CMake showing whether the feature probe
  succeeded, so build logs make the configuration obvious.
- The CMake variable, the `config.h` define, and the `#ifdef` guard must all use the
  same name (e.g. `HAVE_LDAP_SASL_CBINDING`) — three parallel spellings are a
  common source of bugs.

**Reference implementations:**

- `module-openldap/CMakeLists.txt` + `src/QoreLdapClient.h` — `HAVE_LDAP_SASL_CBINDING`
  probe and gates for OpenLDAP 2.6 SASL channel binding
- `qore/lib/qc_errno.qpp` — always-exported `errno` constants with `#ifndef` sentinel
  fallbacks

## Module Search Path

Usage of `%prepend-module-path` / `%append-module-path` is documented for users
in `doxygen/lang/245_parse_directives.dox.tmpl` — syntax, the `${NAME}` macro
table, escaping, and examples. What follows is the resolution model those
directives plug into, which several places in the runtime depend on.

### Layering

The effective search path at any point, highest precedence first:

1. **Per-Program prepended paths** — most-recently-added first, so the last
   `%prepend-module-path` parsed sits at the head
2. **Process `QORE_MODULE_DIR`** entries, plus legacy `%append-module-path`
   additions, which write to the process-global list
3. **Compiled-in defaults** — `${PREFIX}/share/qore-modules/<ver>` and
   `${PREFIX}/lib*/qore-modules/<ver>`
4. **Per-Program appended paths**, in the order added

`ModuleManager` builds this order directly; the per-Program lists live on
`qore_program_private` as `prepended_module_paths` / `appended_module_paths`.

Relative entries are resolved against the process working directory. Before a
source loader receives a file or directory found through this search, the loader
normalizes it to an absolute path. This keeps the module's reported filename,
directory and sibling resource locations consistent: the importing Program's
script directory must not be applied to a search result a second time. Explicit
relative module imports still resolve against the importing script's directory.

For AOT modules without an API-version suffix, source fallback uses the first
matching source in this effective search path, including separated module
directories. The source does not have to sit beside the `.qmod`: distributions
install native artifacts under a multiarch library directory and sources under
the shared-data directory. This also lets an artifact compiled with a different
set of optional modules fall back to source. Explicit `.qmod` paths continue to
use only their sibling source, and API-versioned native modules do not fall back.

### The same order applies at run time

`Program::loadModule()`, `loadApplyToUserModule()` and the `load_module()`
builtin consult the per-Program lists too, in exactly the parse-time order.
Without that, a program could `%prepend-module-path` for its `%requires` and
still have a runtime load resolve against the system path — the same module name
resolving two different ways within one Program.

### Subprogram inheritance

A subprogram inherits its parent's prepend and append lists, appended uniquely,
matching how parse options inherit. A subprogram's own directives extend the
inherited lists rather than replacing them. There is no opt-out.

### Persistence into AOT artifacts

Macro and environment expansion happens **at parse time on the parsing host**,
so the expanded strings — not the directives — are what persist. The AOT writer
emits them as `MODULE_PATH_PREPEND` and `MODULE_PATH_APPEND` sections, gated by
the `QORE_AOT_FEAT_MODULE_PATH_LISTS` feature flag so that older blobs without
the bit simply deserialize to empty lists.

The reader re-applies both lists to the target Program **before any of the blob's
dependency loads run**; for multi-blob batches the per-blob lists are merged and
de-duplicated before `resolveAll()`. This ordering is the whole point: it is what
lets an AOT-compiled binary find its own vendored modules with no host-side
`MM.addModuleDir()` call and no `QORE_MODULE_DIR` set by the launcher.

The consequence for deployment is that an AOT binary whose paths came from an
environment variable needs that variable set at **compile** time, not at run
time.

## Child Modules

`%try-child-module` lets a user module declare an optional extension that the
loader activates automatically. Syntax, version comparison, the three outcomes
(absent / failed / skipped), warning names and `get_module_hash()` introspection
are documented for users in `doxygen/lang/245_parse_directives.dox.tmpl` and
`doxygen/lang/120_modules.dox.tmpl` (`user_module_children`). What follows is why
the mechanism is shaped the way it is.

### Why a parent cannot just load its own extension

Every simpler approach fails, and the reason is specific:

| Attempt | Outcome |
|---|---|
| `%try-module Ext` in the parent | parse time — far too early |
| `load_module("Ext")` in the parent's `init` closure | `PARSE-EXCEPTION: cannot find any namespace or class 'Base'` |
| `load_module("Ext")` lazily on first use | works, but ties activation to a call, cannot tell absent from broken, and needs boilerplate in every extensible base |

The middle row is the one that matters. While a user module's `init` closure
runs, its feature is reserved in `QoreModuleManager::module_load_map` as
`MLS_INITIALIZING` owned by the current thread. When the child then parses
`%requires(reexport) Base`, `loadModuleIntern()` matches `e.owner_tid ==
q_gettid()` and returns `nullptr` **with no exception** — so the parent's
namespace is never merged into the child's `QoreProgram`, and every `Base::`
reference fails to resolve. The parent is published into the module map by
`setupUserModule()` strictly after both the parse-phase and init-phase
reservations are released.

Children can therefore only be attached **after the parent's load has returned**.

### Attach point

Attachment happens at the outermost module-load boundary on the current thread
(`module_load_depth == 0`), not at the end of the parent's own load.

If the parent `P` is loaded from inside another module `X`'s parse, attaching
`P`'s children immediately would run a child's parse while `X` is still reserved
`MLS_INITIALIZING` on this thread — reproducing the failure above one level up
for any child that requires `X`. Deferring to the outermost boundary removes
that class of failure by construction.

Within one drain, children attach in declaration order, depth-first. The drain
runs **before** the parent is merged into the requesting `QoreProgram`, so a
caller sees a complete extension set as soon as the parent is available.

### The child gets the parent's context, not the caller's

A child loads with `pgm = nullptr`: it registers globally and its `init` runs,
but its namespace is **not** merged into any `QoreProgram`. A base module must
not gain symbols from an optional extension, or its API surface would depend on
which extensions happen to be installed. Code wanting the child's classes
`%requires` the child.

Parse options and the module search path come from the **parent module's**
`QoreProgram` (`path_pgm`), not from whichever program triggered the load. This
keeps child resolution deterministic, and lets a parent loaded from a
non-standard search path find its children in that same path.

### A broken child never fails the parent

An earlier implementation raised the child's error and failed the parent's load,
arguing this keeps `%requires Parent` deterministic. **That reasoning was
rejected.** Determinism was never in question — the outcome is already a pure
function of what is installed — and it does not justify the blast radius: one
incompatible optional extension takes down every consumer of the base module,
including all those that never use the extension.

The failure mode was not hypothetical. A stale out-of-tree
`SalesforcePubSubDataProvider` on a single CI runner broke three unrelated
`SalesforceRestDataProvider` test suites this way.

So `failed` joins `absent` and `skipped`: reported, skipped, parent fully usable.
Nothing is added to the caller's exception sink and the parent's load return code
is unaffected. A broken child is always reported, though — unlike `skipped`,
which reflects a deliberate restriction in the container `Program`.

A child that cannot be loaded within the stack of the loading thread is not
broken (issue #6047): that outcome is a function of the thread, not of what is
installed, and recording it as `failed` (final for the process) would make the
module's extensions depend on the stack of the first thread that loaded it. The
child stays pending and the load fails with the error, as the parse of a module
that `%try-module` loads does (see `QoreModuleManager::parseLoadModule()`).

Which errors depend on the thread (`qore_find_thread_stack_error()`):

- `PARSE-STACK-LIMIT-EXCEEDED`, the parse error of code (or of a module) that
  cannot be parsed within the thread's stack, always does.
- `STACK-LIMIT-EXCEEDED`, raised by code that runs while the module is loaded
  or initialized (its constant initializers), does only in a thread whose stack
  is smaller than the default thread stack size
  (`q_thread_stack_smaller_than_default()`: the thread's stack size, as
  determined when its thread data was created, against
  `q_thread_get_stack_size()`, the size that new threads are created with,
  `STACK_SIZE` unless `set_default_thread_stack_size()` changed it). The primary
  thread is never smaller. A module that exceeds a stack of at least the default
  size is assumed to have a bug, such as a recursion without end: `%try-module`
  falls back and an optional child fails with `MODULE-CHILD-FAILED`, as for any
  module that cannot be loaded.
- The rule compares the thread's total stack size, not the stack that remains
  when the module is loaded. A correct module can therefore still be handled as
  one that cannot be loaded (a fallback, a failed child) where it runs short of
  stack in a thread with the default size whose caller has used most of it,
  after `set_default_thread_stack_size()` reduced the default, or in a primary
  thread with a small stack (`ulimit -s`). This is the intended trade-off: the
  rule never makes the loaded modules depend silently on a small custom thread
  stack, and keeps develop's handling of a module's own runaway recursion.

The parse stack reserve of a thread (`q_thread_parse_stack_reserve_exceeded()`,
`qore_parse_stack_reserve()`) is a quarter of the stack that the thread can use
above its stack limit (from where its thread data was created down to the limit:
glibc takes the static TLS from the top of a thread's stack), at most
`QORE_PARSE_STACK_RESERVE` (64 KB) and at least `QORE_PARSE_STACK_MIN_RESERVE`
(8 KB) and what the stack guard lacks of `QORE_PARSE_STACK_MIN_MARGIN` (88 KB),
set in its TLS when its thread data is bound and when the primary thread's stack
size is enforced. It is not what keeps the thread from overflowing its stack:
the stack guard below the limit (`QORE_STACK_GUARD`) does that, and stays the
same in every thread, as the native code that runs past the limit before a
check stops it needs the same stack in every thread. The reserve makes a parse
stop before the stack that it uses between two checks reaches the limit, and,
with the guard, is the stack left for the native code that runs between two
checks: the initialization of a binary module after the check of its load, for
example. A thread of about 336 KB or more has the largest reserve; in a smaller
thread on x86_64 and aarch64 (80 KB guard), that code has the guard and a
smaller reserve, at least 88 KB together; where the guard is small (ppc64,
sparc, parisc), the reserve is always the largest one.

Every module load that loads or merges a module makes the same check
(`qore_module_load_check_stack()`, called by
`QoreModuleManager::loadModuleIntern()` and, for a statically linked AOT
module, by `registerAOTStaticModuleIntern()` before it initializes the module or
merges it into the `Program`): with less than the thread's parse stack reserve
left above its stack limit, the
load raises `PARSE-STACK-LIMIT-EXCEEDED`, so the dependencies of AOT and binary
modules and child modules, which have no parse of their own to check, stop at
the same point as a source parse. The check sits after the requests that need no
stack and return at once: the `qore` feature (a version check) and a feature
that the target `Program` already has (`hasFeature()`), so that a
`%requires json` in a Program that has json succeeds with any stack (a run-time
`load_module("json")` returns before the module manager then). The error is
located as a parse error is: at the directive of the nearest module load in
progress that a parse directive made and that has a location. The search goes
outward through the loads in progress, passes the parse-time loads that have no
location (`ModuleManager::parseLoadModule()`, called by a binary module or by
qcc), and stops at a load made at run time by
`QoreModuleManager::runTimeLoadModule()`, whose error has the run-time location
where it was made. The other loads that push no frame (`loadProviderModule()`,
`loadModuleForReexport()`, and the loads of `issueParseCmd()`, for a
`%module-cmd` directive, and of `issueRuntimeCmd()`) are not recorded, so their
errors take the location of the directive of the enclosing load, if any. It
comes before every path that does need stack: a reload (`QMLO_RELOAD`, which
parses the module again), the merge of a module that is already loaded into
another `Program` (a run-time `Program::loadModule("json")`, for example) and a
new load. The merge path (`qore_check_load_module_intern()`) loads the module's
pending optional children (`queueChildModules()`, the parse of a source module)
and merges the module into the `Program` (`addToProgram()`, which runs the
namespace initialization of an AOT module), so it needs stack as a new load
does, and a thread that has less than the reserve left cannot parse code
either.

An AOT module compiled when the module of one of its `%try-module` directives
was missing is stale once that module can be loaded; the check
(`QoreModuleManager::findAvailableOptionalModule()`) loads it to find out. A
load that fails with an error that depends on the thread does not answer the
question, so it fails the load of the AOT module, instead of loading it as it
was compiled (with the branch for the optional module being unavailable) in a
small thread and finding it stale in a larger one.

### Errors that a load drops

Values are released after the locks, as their release can run code. A load
collects the errors of what it can do without (a child or an optional module, a
compiled module replaced by its variant or its source), and the caller of the
load releases them after the locks that it took for the load:
`QoreModuleLoadDroppedExceptions`, declared before those locks. The module
manager's lock stays held in between, because the loader looks for a module's
optional modules before it reserves the module's name. Errors with plain values
only are released at once.

An object in an error that a module load drops is destroyed when the load that
dropped it has returned to its caller. The order of the load's own errors does
not depend on it; the errors of the objects' destructors are reported after the
load. In a nested load (one made by the code of a module that is being loaded),
the locks of the outer load, such as a Program's parse lock, are still held then.
The child modules of a module loaded in a nested load are loaded by the outermost
load, which drops their errors.

### The reservation of a module's name

A module's name is reserved by one thread at a time: `ModuleLoadMapHelper` enters
it in `module_load_map`, and `waitForModuleLoad()`, at the start of a load, waits
for a load of the name in another thread. A search for optional modules (those
that a compiled module was compiled without) comes before the reservation, so
that an optional module that requires the module itself can be loaded; it releases
the module manager's lock while it loads a module. After it, `isNameTaken()`
tells whether another thread has reserved the name or registered the module in
between. If so, the load starts again from its first check: nothing that it read
before is used, it waits for the other load, and it gets the module or the error
of that load. What the search loaded stays loaded. Otherwise the lock is held
until the name is reserved. A module that the thread itself registered during the
search does not count. Modules linked into a program
(`registerAOTStaticModuleIntern()`) use the same two functions.

### Teardown, cycles, and concurrency

A child holds references to the parent's classes and registers data into the
parent's structures, so the parent must be destroyed after the child. A child
declaring `%requires(reexport) Parent` records that edge automatically; for those
that do not, the attach step records it explicitly with
`setUserModuleDependency(parent, child)` — but only when both are user modules,
since binary modules are not torn down by `delUser()` and must not be tracked.

Three re-entrancy cases are handled without new locking:

- **Mutual child declarations** — the second attach re-enters for a parent
  already attaching on this thread and is skipped via a thread-local in-progress
  set; both modules load, neither recurses.
- **A child loaded explicitly that pulls in its parent** — when the parent then
  attaches that child, the loader sees the child's own in-progress reservation
  owned by this thread and returns without error; the in-flight load completes
  and the child is recorded as attached.
- **Concurrent loads of one parent on two threads** — both run the attach loop
  and serialize per child on the existing `module_load_map` reservation; status
  bookkeeping is idempotent under the module-manager mutex.

### Surviving AOT compilation

`QORE_BUILD_AOT_MODULES` defaults to `ON` and a `.qmod` wins over `.qm` in the
search order, so a qlib module normally reaches deployments as an AOT binary
module. If child declarations did not survive AOT, the feature would be silently
inert exactly where it matters.

- `QoreAOTModuleInfo` carries a `child_modules` list, populated by the same raw
  source scan that collects `%requires` dependencies. Children are **not** emitted
  as module dependencies: a dependency is mandatory and loads before `init`, a
  child is optional and loads after.
- The generated description function calls `qore_aot_fill_module_children()`, a
  separate entry point from `qore_aot_fill_module_desc()` so that previously
  compiled artifacts — which never call it — keep working unchanged.
- `QoreModuleInfo` has a matching field; the loader copies it onto the module
  object, after which binary and user modules share one attach implementation.
- The Program supplying parse options and search path comes from
  `qore_aot_get_module_pgm()`, since an AOT-compiled user module has no
  `QoreUserModule` but does register a module Program with the AOT runtime.
  Without this, a child installed beside its AOT parent outside the standard
  search path is reported absent.
- An AOT child loaded with `pgm = nullptr` is initialized in its private module
  Program after registration, so its `init` runs as it would from source while
  its namespace still stays out of the parent. Init side effects execute only
  during the first shared AOT initialization; importing the child explicitly
  later does not repeat registrations. An exception from that initializer keeps
  its original error code and detail, marks the attachment failed, and is
  reported and skipped exactly as a source child's `init` exception is.
- The directive is stripped from embedded source before it is re-parsed at
  runtime (`stripRequiresDirectives()`), because by then the declaration has
  already arrived through the description function.

## Module Teardown Order

`qore_cleanup()` deletes the loaded modules in `QoreModuleManager::delUser()` and
`QoreModuleManager::cleanup()` (`lib/ModuleManager.cpp`). The invariant is that
**the classes of a module outlive every object of them**: a destructor runs in the
Program of its class, and once that Program is deleted the destructor fails with
`PROGRAM-ERROR: the Program accessed has already been deleted`. Objects of a module's
classes can be held by:

1. the data (globals, class static variables, opaque references) of the module
   Programs — of user modules and of AOT user modules (`.qmod`);
2. the constants of the module Programs, which are released only when the module is
   deleted;
3. Programs that a native binary module (a binary module that is not an AOT module)
   owns and deletes only when it is deleted, such as the global context Program of
   the jni module; the class static variables of an imported class are shared, and
   the last Program sharing them releases them, which can be such a Program.

The teardown handles each holder:

- **Phase 0** (`delUser()`): the `del` callbacks of all user modules run.
- **Phase 1** (`delUser()`): the namespace data of every user and AOT module Program
  is cleared, and the cycles held up by opaque references that they own are broken,
  while every module Program exists (holder 1). The user and AOT modules are cleared
  together, each before the modules that it requires, directly or through other
  modules, with the requirements recorded at run time that `cleanup()` also orders by
  (`getTeardownModuleDependencies()`, `qore_order_module_programs_dependents_first()`):
  the objects that a module's data holds can be objects of the classes of a module that
  it requires, whose destructors use the static variables of their own classes
  (qore#7432). A cycle is broken only after all modules outside it that require it have been cleared.
  As in `cleanup()`, the first choice is a module that the remaining modules require only at run time.
  Module names decide ties. The opaque targets are
  broken in the same order.
- **Phase 2** (`delUser()`): user modules and native binary modules are deleted in
  dependency order. A native binary module is deleted first, as soon as no module
  left requires it (`deleteUnrequiredNativeModule()`): its `module_delete` function
  deletes the Programs it owns, which releases their objects while the Programs of
  their classes exist, and while the services that destructors use (the asynchronous
  I/O controller and thread pools, stopped after `delUser()`) still run (holder 3).
  A user module is deleted after the user modules requiring it (holder 2), and not
  while it is imported into a Program that still holds data
  (`qore_program_private::getUserFeaturesOfProgramsWithData()`), as such a Program
  is owned by a binary module that cannot be deleted yet. A user module that an AOT
  module requires, and one still held when nothing else can be deleted, is left to
  `cleanup()` with the user modules it requires.
- **`cleanup()`**: the modules left (AOT modules, the native binary modules that AOT
  modules or user modules left require, and the user modules left) are deleted in
  dependency order: a module only after every module left that requires it — AOT
  modules from their compiled dependencies, native binary modules from
  `qore_module_dependencies`, user modules from their `%requires` of user and binary
  modules. Of the modules that can be deleted, a native binary module is deleted
  first; then the modules that a native binary module left requires (they block it);
  then the other modules, by name within a rank. Whether a module is a user module or
  an AOT module does not change its rank: a stale AOT module that falls back to its
  source is the same module and is deleted in the same order (qore#6251).

The Programs that a native binary module owns are deleted by the module itself:
Qore does not clear their data, as an owner can still use its Program (a module's
program cleanup callback can delete it, for example). Their objects are released
while every module exists and the library's services run only if the native module
is deleted in `delUser()`, that is, if no AOT module requires it.

A dependency cycle (a native binary module required by a module whose classes its own
Programs hold objects of, for example) cannot be ordered and is broken at the module
of the lowest rank, and of those, at a module that the modules left require only
because it was applied to their Programs at run time (`load_module()` called from
their code; `runtime_dep_map`). A module that requires another with `%requires` can
hold objects of its classes in the constants of its Program, initialized when it is
parsed; a module loaded later from its code cannot be in them. A cycle made by a
run-time load (a module loading a module that requires it, maybe indirectly) is thus
broken at the module loaded, and every module required with `%requires` is still
deleted after the modules requiring it. A native binary module must also release
everything it holds in Qore — Programs and exception sinks — in its `module_delete`
function, while libqore exists: `qore_cleanup()` frees the thread infrastructure
afterwards, and an `ExceptionSink` with exceptions that is a static object reports
them only when static objects are destroyed, which then crashes.

Tests: `examples/test/qore/misc/module-loader/module-teardown/module-teardown.qtest`
(user and AOT module dependency order, opaque cycles, exit status),
`examples/test/qore/misc/module-loader/teardown-order/teardown-order.qtest` (cycles
through a run-time load, with stale AOT modules loaded from their sources) and
`examples/test/module-cpp-api/program-owner/program-owner-teardown.qtest` (Programs
owned by a native binary module).

## %include Deprecation (Modules)

The `%include` parse directive is deprecated for Qore user modules in this
repository. It should not be used in new modules, and existing uses should be
migrated.

Preferred alternatives:

- Use directory modules and rely on Qore's module loading to bring in all
  module files from the module directory.
- Split optional features into separate modules rather than `%include`ing extra
  files conditionally.

Current usages to migrate:

- `qlib/QoreRepl.qm` (includes core and WebSocket implementation files)
- `qlib/QUnit.qm` (commented examples only)

## Tests

- New modules must have tests under:
  - `examples/test/qlib/<ModuleName>/`
- Pin in-repo modules with `%prepend-module-path "${SCRIPT_DIR}/<relpath>/qlib"` followed by plain
  `%requires <ModuleName>` — **not** a relative path such as `%requires ../../../../qlib/Foo.qm`.
  The prepended directory is consulted ahead of `QORE_MODULE_DIR` and the compiled-in defaults
  (see [Module Search Path](#module-search-path)), so the local development version wins while the
  test still exercises the normal resolution order, including the `.qmod` preference. A relative
  path bypasses that resolution and loads the `.qm` source directly, so the test covers a different
  loading path than the rest of the suite.
- Use `%try-module` patterns in tests to allow skipping when optional modules are not available.
- Modules delivered with Qore itself are always available and should use hard `%requires` — they
  do not need the `%try-module` pattern. That covers the user modules under `qlib/`
  (`HttpServer`, `Mime`, `Logger`, `HttpServerUtil`, `DataProvider`, `ConnectionProvider`,
  `QUnit`, …) **and** the binary modules built from this repo under `modules/` — notably
  `json` and `yaml`, which are built here and required by standard library modules and their tests.
- Only use `%try-module` for binary modules from other repos (e.g., `xml` from module-xml,
  `sqlite3`, `uuid`) that may not be installed.

## Checklist

- [ ] Correct layout chosen (directory vs single-file)
- [ ] `.qm` location matches layout
- [ ] all parse directives in the main .qm file for separated modules
- [ ] `%modern` used / redundant parse directives (`%new-style`, `%require-types`, `%strict-args`, `%enable-all-warnings`) removed
- [ ] `CMakeLists.txt` module registered with a single `qore_user_module()` call (directory path for directory modules, `.qm` path for single-file modules) — no separate doc-list or packaging variables, and no dependency list (dependencies come from `%requires`)
- [ ] any non-source assets the docs need (logo SVGs, YAMLs) passed as extra-file arguments to `qore_user_module()`
- [ ] Docs module list (`doxygen/lang/120_modules.dox.tmpl`) updated when applicable
- [ ] entry in the language release notes for new modules or updates (`design/release-notes.md` says on which page)
- [ ] Tests added/updated for the module
- [ ] External module dependencies use `%try-module` (not `%requires`) — except modules delivered with Qore itself (e.g., `HttpServer`, `Mime`, `Logger`, `DataProvider`) which are always available and use hard `%requires`; only in-repo modules and Qore-delivered modules use hard `%requires`
- [ ] Binary module `QoreNamespace` constructor uses full path (e.g., `"Qore::ML"`, not just `"ML"`)
- [ ] QPP `ns=` attribute matches the full namespace path
- [ ] all scripts have the execute bit set
- [ ] all tests and scripts use `%modern`
- [ ] tests pin in-repo modules with `%prepend-module-path` + plain `%requires <ModuleName>`, not relative `.qm` paths
- [ ] module mainpage has `@section <lowercasemodname>intro` as first section
- [ ] documentation section IDs use `<modname>` prefix (not underscored variants)
- [ ] all doxygen `@code` blocks containing Qore source use `@code{.py}` (never `@code{.qore}` or bare `@code`)
- [ ] non-trivial modules split docs into topical subpages (`getting-started`, `cookbook`, feature guides, `helper-modules`, `release-notes`) with a concise mainpage index; every file wired into `QORE_DOX_TMPL_SRC`
- [ ] release notes live on their own page, not on the mainpage
- [ ] external modules with user sub-modules: two-phase doc build configured via `qore_binary_module_two_phase_docs()`
- [ ] `CMakeLists.txt` dependency declarations match actual code usage — no "optional" deps that the source unconditionally includes
- [ ] optional C library features detected with `check_symbol_exists()`, propagated via `config.h`, always-exported constants use `#ifndef` sentinel fallbacks in `.qpp`, and runtime paths raise a clear version-specific error via `#ifdef HAVE_*` gates
