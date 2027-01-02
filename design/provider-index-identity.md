# Stable provider-index content and module dependencies

Copyright 2026 Qore Technologies, s.r.o.

## Problem and authority

A provider index is a derived description of installed provider capabilities.
Its dependencies identify modules, not the source or AOT artifact selected by
the loader. `SftpPoller.qm` and `SftpPoller.qmod` implement the same module; a
packaging change alone must not change the dependency. A generated date example
must not change the description merely because the clock advanced.

The observed SFTP app and seven action contracts are identical. Normal loading
prefers the compiled artifact. An old index can explicitly select source, but
this does not justify changing loader precedence or introducing a new global
discovery-isolation mode.

## Design

1. Keep `DataProviderActionCatalog.getModulePathsForApp()` unchanged as physical
   registration provenance. During index generation, resolve these exact paths
   against one snapshot of the runtime module registry, taken after deferred
   registration completes. Persist the registry's exact module names in
   `factorymap`, `appmap`, and `schememap`. Do not derive names from filenames,
   presentation strings, suffix removal, or locale. Unknown explicit paths fail
   before publication rather than inventing ownership.
2. Seeded routing is supported. Already-logical names, including optional known
   factories not installed on this host, remain names. Exact loaded artifact
   paths are migrated through the registry. Unresolved explicit paths are rejected.
   The host seeds its explicitly loaded providers by their declared module names.
3. Existing index readers already accept names through `load_module()`. Preserve
   legacy path loading for compatibility; rebuilding migrates those references.
   Loaded-module filtering recognizes exact registered names and physical paths,
   without the old `.qm`-only basename heuristic.
4. Default date examples use `2000-01-01T00:00:00Z`, just as default integer and
   string examples already use fixed samples. This applies recursively through
   the existing example traversal, without altering its cycle/memoization rules.
   Explicit examples, defaults, allowed values, and provider overrides retain
   their existing precedence and exact values. Examples are illustrative, not
   current-time defaults for executing an action.
5. Preserve native serialization and atomic file publication. No timestamps,
   examples, schemas, or dependency identities are omitted by downstream equality
   checks. A genuinely different named dependency or authored value remains drift.
6. Application acceptance testing exposed AOT preflight importing private dependencies into
   the host Program. Register these providers globally with the caller's resolution
   context, then let AOT initialization import them into the module's own Program.
   Preserve explicit reexports and genuine collision errors. Test against source
   loading without excluding compiled application modules or suppressing fallback warnings.
7. Provider-owned illustrative samples must also be stable at their source. Mews
   order-item/payment search ranges use January 2024 UTC boundaries (start before
   end), and FilePoller timestamp examples use the fixed UTC sample. These edits
   change only examples, not defaults, query execution, or actual event timestamps;
   downstream comparison still treats every authored example as significant.

## Implementation and acceptance sequence

- Qore: native dependency generation and loaded filtering; stable fallback date;
  module release notes and regressions for native names, legacy paths, unresolved
  ownership, repeated builds, failure-before-publication, nested dates and authored
  values. Rebuild the affected AOT module targets before testing.
- Exercise source and compiled provider forms in independent processes. Verify
  name-based loading prefers the compiled form but both generate identical index
  dependencies and semantic metadata. Verify the normal lazy reader loads named
  dependencies and still accepts old explicit-path indexes.
- In the host application, use named seeds, require the new native builder, retain strict comparison,
  and test named dependency changes plus authored date/example changes. Rebuild,
  install, restart, reconcile the live index, and verify independent discovery
  twice. Keep module search paths unchanged in host tests.

Reference population follows successful native agreement: compare each producer's
actual inputs, stage only affected collections, verify content/retrieval and swap
aliases atomically with retained rollback generations. This work does not claim
the separate architecture/docs provenance, mandatory grounding, or full Vertex
hierarchical scenario acceptance is complete.
