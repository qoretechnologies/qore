# AOT feature words (qore#8615)

## Problem

The header of AOT metadata has one 64-bit word of required features, `feature_flags` (`QORE_AOT_FEAT_*`), and all 64
bits are used: bit 63 is `QORE_AOT_FEAT_NATIVE_CLOSURE_BODY`.  A change that needs a new feature bit has nowhere to
put it; until now such changes used per-record flags with the batch format version (ex: the closure flags of #8613),
which code that reports or checks the feature word cannot see.

## Format (v58, the AOT7 batch)

The header grows from 60 to 68 bytes (`QORE_AOT_HEADER_SIZE`); the 8 bytes after `feature_flags` are a second word of
required features, `feature_flags2` (`QORE_AOT_FEAT2_*`, bits 0-63), little-endian like the other fields:

|!Bytes|!Field|!Notes
|0-51|as before|magic, version, flags, parse options, section count, label, max opcode, Qore version, compression, source hash
|52-59|`feature_flags`|word 1: `QORE_AOT_FEAT_*`, unchanged; all 64 bits assigned
|60-67|`feature_flags2`|word 2: `QORE_AOT_FEAT2_*`, see "Bits of the second word"

The section directory, string pool and data follow the 68-byte header as they followed the 60-byte one; nothing else
moves.  The format version is v58, the version of the AOT7 batch, which this change shares with the batch's other
format changes (the closure flag of #8613): `QORE_AOT_FEATURE_WORD2_VERSION = QORE_AOT_BATCH_AOT7_VERSION` (58), and
`QORE_AOT_BINARY_MIN_VERSION` was v58 with it.  The current format is v67 (adds the opcodes of the comparisons in
the form of a reference's target type, and native code reads the size and the elements of a list at the offsets that
`qore_rt_value_layout` gives; v66 added opcode `ReleaseIndexReceiver`, qore#9234), with minimum v67 (native code checks
for a failed allocation after the calls of runtime helpers that report it as an exception, qore#8958, every image
names the contained modules, qore#10145, and native code makes weak references with
`qore_rt_make_designated_weak_value()`, qore#9670); its header, as those of v59 to v66, is that of v58.

## Reader compatibility

- A reader of v58 or later refuses an older image by its version before it reads past the version field: the reader
  checks the magic and the version first, and only then that the input holds the whole 68-byte header, so that an old
  image shorter than 68 bytes is refused as an old version, not as a truncated header.
- An older reader refuses a v58 image by its version (`unsupported binary format version 58 ... please update your
  Qore installation`); it never reads the second word, so the larger header cannot be misread.
- Within a version, an image that requires a feature of either word that the reader does not know is refused, as for
  the first word before: `QORE_AOT_SUPPORTED_FEATURES` and `QORE_AOT_SUPPORTED_FEATURES2` are the known bits, and
  `qore_aot_check_features()` is the one check that the loader (`checkAOTFeatureCompatibility()`) and the
  registration of a script object (`qore_aot_script_register_native()`) use.  The error names the word and the bits.
  The words thus keep their meaning apart from the version: an image is refused by every reader that does not know a
  feature that it requires.
- qcc records the known bits of both words in the build information of an artifact (`supported-features`,
  `supported-features2`), and `qcc --dump-info` prints both words.

## Writer

`QoreAOTBinaryWriter::feature_flags2` is the second word of what the writer emits: a serializer that writes a record
in a form that needs a bit of the second word sets the bit on the writer, and `finalize()` writes the bits of the
header it is given together with the writer's.  The writers of the declaration digests copy the word from the writer
like the first one.  An image without a record that needs a bit has a second word of 0.

## Bits of the second word

|!Bit|!Feature|!Set on an image with
|0|`QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN` (qore#9944)|a `splice` or `extract` whose length or substitution is given and is not a literal: bits 0x40 (length) and 0x80 (substitution) of the byte of the operation in the record of the lvalue path; the length of the record is unchanged
|1|`QORE_AOT_FEAT2_EXIT_BLOCK_STACK`: the registration of an exit block checks the stack left for the block; the bit 0x80 of the handler type of an `OnBlockExit` record says which registrations do|an image with a function that has such a registration (`writeOnBlockExit()`)

The exit blocks of an image without bit 1 are registered without the check (`native-block-exit-handlers.md`); such an
image compiled by another build of libqore is refused before, by the AOT runtime identity.

## Which features use the words, which use per-record flags

- A feature bit (word 1 is full, so word 2) is used for a change that a reader must know to read an image at all: a
  record or a field whose presence the record itself does not announce, or a value that an older reader of the same
  version would read wrongly.  The bit is set only on images that use the change, so that images without it stay
  readable by a reader that does not know it.
- A per-record flag is used only for optional data that the record itself announces and that every reader of the
  version reads (or skips) correctly, such as an optional field behind a flags byte that the format has always had.
- A change that every image of a version has gets the version, not a bit.

## Which features move

None.  The bits of the first word keep their numbers and meaning: moving one would change every reader branch that
tests it and gain nothing, as the version bump already separates the images.  New features take bits of the second
word from bit 0; the closure flag of #8613 stays a per-record flag: the readers of the closure flags refuse the
bits that they do not know, so the record announces it.

## Tests

`examples/test/ir/AOTFeatureWords.qtest` runs `qore-aot-feature-words-test` (`examples/test/ir/aot_feature_words.cpp`):

- an image written with bits in the second word is read back with the same bits, and with a 68-byte header;
- an image that requires a bit of the second word is refused by a reader whose known bits of the second word lack it
  (the error names the second word and the bit), and accepted by one that knows it; likewise for the first word;
- an image with a second word of 0 is accepted by the current reader;
- an image of the last version with the 60-byte header (v57) is refused by its version, also one shorter than the new
  header, and so is an image of the version before the format floor.
