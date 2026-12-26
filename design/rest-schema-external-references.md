# External References of REST Schemas

Copyright (C) 2026 Qore Technologies, s.r.o.

## Overview

An OpenApi3 or Swagger schema reads the files of the external references of its document (`"$ref": "file.json#/A"`)
when it builds the document and, for references resolved on demand (`resolveSchemaObject()` and the others), later.
Three questions decide whether a file is read:

- **whose reference is it**: a reference that the document names itself (also in the files of its own references)
  is the document's; a reference that other code gives to a method of the schema is that code's input;
- **whose permission applies**: the document's references are read with the permission of the code that built the
  schema, also when the schema resolves one for other code, such as the code that the host lends the schema to; a
  reference that other code gives is read only if that code may read the file itself (qore#6980);
- **where does the document come from**: a document from a location that is not a local file (such as an HTTP server)
  does not choose local files. Its references, also those that other code gives to a method of the schema, are read
  only below the directory in the `def_path` option: an absolute path or one with a `..` segment is refused, and
  without the option every file is. A text given without a location counts as the code's own. Links in the directory
  are followed, as whoever gives the directory answers for what is in it.

A document that is copied to a local file loses this answer, as the file is local. `RestSchemaImporter::import()` in
the RestSchemaActions module, which writes such copies, therefore refuses a document with an external reference if its
source is not a local file. It checks the document before it writes it, so no file is left after a refusal. It looks
for the references itself, as the loader does not refuse one in a discriminator mapping: it leaves a mapping that
cannot be resolved to the validation that needs it.

These answers are kept in a `RestSchemaValidator::RestSchemaExternalReferences` object, which the schema holds in a
`private:internal` member (`OpenApi3Schema::ext_refs`, `SwaggerSchema::ext_refs`): the references that the document
names, the directory that relative references are read from (the `def_path` option), the schema format and the
document identity (the hash of its source), whether the document comes from elsewhere (`isRemote()`), whether the
builder may read files (`filesAllowed()`), and whether the
builder was trusted (`isTrusted()`). The schema reads the file of a reference only through this object
(`getFilePath()`), never through its own `def_path` member.

## Serialized data

A deserialized schema does not parse its document again, so its serialized data carries the references and the
permission. Data is produced by whatever code serializes, and a deserializer cannot tell from the data alone who
produced it: data that other code produced must not name files for the deserializing code to read with its own
permission (qore#9182). The rule:

- **Trusted code** is code that is not sandboxed, does not act for sandboxed code
  (`SandboxManager::createsSharedObjects()`) and is not restricted from the `FILESYSTEM` functional domain.
- References are **trusted** when trusted code built the schema, or deserialized trusted data of it; a copy is
  trusted only if the copied references are and the copying code is trusted, and reads files only if both may.
- When trusted code serializes trusted references, the data carries a **seal**: an HMAC-SHA256 over an unambiguous
  encoding (a JSON list) of the seal version, the schema format, the document identity, the directory of the
  references (`null` if none), whether the document comes from elsewhere and the sorted references, with a key of 32
  random bytes that the class creates when the module is loaded (`get_random_bytes()`), keeps in a `private:internal`
  static member, and never serializes.
- When the data is deserialized, the references and the permission are restored only if trusted code deserializes
  it and the seal matches (compared in a time that does not depend on where the seals differ), and the schema checks
  that they are the references of its own document, format and directory (its `def_path` member must be the sealed
  one). Trusted references always allow files, as trusted code is not restricted from the file system, so the
  permission is not in the data. Other data restores no references and no permission: every external reference
  that the schema has not resolved raises `PERMISSION-DENIED`, whatever code resolves it, before any file is opened.
- A schema restored from serialized data, trusted or not, and any copy of it read only the files of the sealed
  references of the document (`checkOtherReference()`): the rest of the data is not sealed, so a reference that it
  names, such as a discriminator mapping that is resolved when a value is validated, can come from changed data; it
  is refused whatever code resolves it, also a reference that the code using the schema gives.

Inputs of a file read and how serialized data handles each one:

- the reference string: sealed (own references) or refused (any other reference of a restored schema);
- the directory of relative references (`def_path`): sealed, compared with the schema's member and read only from
  the sealed copy;
- the origin of the document (`remote`): sealed; the loaders' `fromUrl()` take it from the location that they read, and
  code that reads the text itself gives the location to `fromString()` in the `document_location` option;
- environment variables in a reference: none is replaced, the location is taken as it is written, whoever loads the
  document;
- the import callback (`try_import`): code, which serialized data cannot hold;
- the document identity (`hash_str`): sealed, but not bound to the rest of the data (see Limits).

The class is `final`, and its state, the seal computation and the key are `private:internal`: sandboxed and
restricted code can read none of them, also through the `reflection` module, which applies the language's member
access to such code (see [reflection-caller-privilege.md](reflection-caller-privilege.md)); trusted code can, as it
can read every member (see the storage rule in [module-sandboxing-audit-guide.md](module-sandboxing-audit-guide.md)).
References that sandboxed or restricted code creates are never trusted, so trusted code that serializes them adds no
seal.

An OpenAPI 3 schema object resolves the discriminator mappings of its document when the document is built and
serializes the mapped schema objects with its own data (qore#6947). Those carried mappings are data as well:

- A deserialized schema object that has its document uses them only if the data of its document is trusted
  (`OpenApi3Schema::externalReferencesTrusted()`); otherwise it resolves the mapping again from its document, which
  reads no file.
- A schema object without its document uses the mappings that its data carries: data of the object alone, data that
  names no document for it (also data of a document whose schema object had its document reference removed, which
  untrusted data can do), or an object whose document was destroyed since. Those branches are objects of the same
  data, which its source could equally have put in the place of the branch that the document names, and they read no
  file.
- In both cases, a carried branch whose own carried mappings lead back to the object is refused with
  `INVALID-REFERENCE`, as one resolved from a document is, since validation follows mapping edges with the same
  value. The seal of trusted data covers the format, the document hash, the references and the directory, not the
  content of the schema objects, so trusted data is checked as well.
- A schema object cannot tell whether the data that it was deserialized from held its document, so the data of a
  document whose schema objects name no document is not refused: refusing it would take a walk of every schema
  object of the document at each deserialization, and it would refuse nothing that such data cannot do otherwise.

## Limits

- The key belongs to the process: data persisted and deserialized in another process reads no files of its external
  references; such a schema is built again from its document.
- The seal binds the references to the identity that the data gives for its document, not to the rest of the data:
  a deserialized schema holds its object graph, not its source, so its identity cannot be computed again from it.
  Data of other content that gives the identity of a sealed document can read the files of that document's sealed
  references, which the code that built it chose, from its sealed directory, and no other file.

## Tests

`examples/test/qlib/RestSchemaValidator/SchemaReferenceOrigin.qtest` (both formats): the files that documents from a
server, a file and a text read, with and without a directory, through the loaders, the REST clients, the ping of a
connection and the data providers, and in copies and serialized data.

`examples/test/qlib/RestSchemaValidator/SerializedReferenceTrust.qtest` (both formats): data of trusted code reads
its references, also for code restricted from the file system that it lends the schema to; changed, unsealed or
forged data, sealed references of another document (with its identity and with that of the data) or of the other
format of the same source, data with a changed, added or removed directory of the references, a discriminator mapping
changed in sealed data,
data that sandboxed code changed, data that restricted code deserializes or copies and data of another
process read no files, which the test proves with a directory in place of the named file; references that sandboxed
or restricted code creates are never sealed; sandboxed and restricted code can neither read nor change the key, call the
seal computation or the comparison, or change the state of references by reflection, by a subclass, by direct access
or through a debugger, and serialized data never holds the key. The carried discriminator mappings of changed data are not used
(same test), and `examples/test/qore/security/file-apis-restricted-loaders.qtest` checks that a mapping that the
document names and the data does not hold is resolved from its file only by trusted code or a lent schema of the host.
