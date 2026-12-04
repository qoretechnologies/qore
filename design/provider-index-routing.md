# Provider index routing file checksum

`ProviderIndexUtil` publishes a data provider index as a routing index (`qore-routing-index.yaml`), a metadata cache
manifest and chunks, and optionally a canonical index file.  The routing index is written last, atomically (a temporary
file in the index directory, synced, then renamed over the target: `writeFileAtomic()`), so it publishes the index.
Its `routing_sha256` member protects it against corruption; every other file is protected by a digest of its bytes
that the routing index or the manifest records.

## The checksum is over bytes, never over a re-serialization

The checksum is always verified with the bytes of the routing index file.  The reader never serializes the parsed
index again to verify it: the output of the YAML emitter is not stable across releases (qore#8377 quoted mapping keys
that resemble scalars of other types, such as `null`, which changed the text of indexes already on disk), and an index
on disk must stay valid whatever the current emitter writes.

## Version 5 and later

- The last line of the file is exactly `routing_sha256: "<64 lower-case hex digits>"` followed by a line feed.
- `routing_sha256` is the SHA-256 digest of every byte of the file before that line, including the line feed that ends
  the line before it.
- The reader parses only the text before the last line and takes the checksum from the last line; no member of that
  text may decode to `routing_sha256` (however it is quoted or escaped), and the file has no carriage return (a file
  with CRLF line breaks is rejected, not normalized).
- The writer serializes the index without the checksum, checks that the text ends with a line feed and has no
  carriage return, appends the checksum line and writes the file atomically.

## Versions 2 to 4

Their writers also wrote `routing_sha256` last (it was the last member assigned), so every routing index ends with its
checksum line, and the reader parses every version the same way.

The checksum of these versions is the digest of the YAML (`make_yaml(..., BlockStyle)`) of the members in
`RoutingIndexLegacyChecksumKeys` that the index has, in that order (`factorymap`, `appmap`, `schememap`, `version`,
`data_sha256`, `data_size`, `canonical_yaml`, `metadata_cache_version`, `metadata_cache_sha256`, `altmap`).  The
writer emitted every top-level member with the same text in the file, so the reader assembles that text from the
blocks of the file instead of emitting it again.  The split is strict and fails closed:

- a block starts with a line at column 0 of the form `name:` followed by a space or the end of the line, where `name`
  is one of these members or `routing_sha256`, and no earlier block has the same name;
- every other line of a block starts with a space or is empty: an empty line never starts a block, and the emitter
  writes one inside a multi-line quoted scalar (a mapping key with a line feed is written in single-quoted style, with
  an empty line for each line feed; values are written in double-quoted style with escapes, on one line); the
  `routing_sha256` block is one line;
- `factorymap`, `appmap`, `schememap`, `version` and `routing_sha256` must be present;
- any other line (a comment, a document marker such as `---` or `...`, an empty line before the first block, a
  tab-indented line, an unknown member), a carriage return or a missing final line feed means that the checksum cannot
  be verified.

A routing index that fails verification is reported as corrupt (`PROVIDER-INDEX-ERROR`), and the canonical index file
is read instead if there is one.

## Integrity scope

The checksum detects corruption (a truncated, partially copied or damaged file, or a file edited without updating
it); it does not authenticate the writer: anyone who can write the index directory can write a routing index with a
valid checksum.  Who can publish an index is decided by the file system permissions of the index directory.

## Compatibility

A reader that supports versions up to 4 rejects a version 5 routing index by its version check (`routing.version <=
RoutingIndexVersion`) before it verifies the checksum: it reports the routing index as corrupt or of an unsupported
version and does not use it, as for any newer version; the index is then read from its canonical file, if one was
published, or must be built again.  Tests: `examples/test/qlib/DataProvider/ProviderIndexRoutingChecksum.qtest`,
which also verifies the version 4 develop fixture (`ProviderIndexDevelopFixture`) with its bare `null` key.
