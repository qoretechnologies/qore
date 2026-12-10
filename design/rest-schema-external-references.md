# External References of REST Schemas

Copyright (C) 2026 Qore Technologies, s.r.o.

## Overview

An OpenApi3 or Swagger schema reads the files of the external references of its document (`"$ref": "file.json#/A"`)
when it builds the document and, for references resolved on demand (`resolveSchemaObject()` and the others), later.
Two questions decide whether a file is read:

- **whose reference is it**: a reference that the document names itself (also in the files of its own references)
  is the document's; a reference that other code gives to a method of the schema is that code's input;
- **whose permission applies**: the document's references are read with the permission of the code that built the
  schema, also when the schema resolves one for other code, such as the code that the host lends the schema to; a
  reference that other code gives is read only if that code may read the file itself (qore#6980).

Both answers are kept in a `RestSchemaValidator::RestSchemaExternalReferences` object, which the schema holds in a
`private:internal` member (`OpenApi3Schema::ext_refs`, `SwaggerSchema::ext_refs`): the references that the document
names, the schema format and the document identity (the hash of its source), whether the builder may read files
(`filesAllowed()`), and whether the builder was trusted (`isTrusted()`).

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
  encoding (a JSON list) of the seal version, the schema format, the document identity, the file permission and the
  sorted references, with a key of 32 random bytes that the class creates when the module is loaded
  (`get_random_bytes()`), keeps in a `private:internal` static member, and never serializes.
- When the data is deserialized, the references and the permission are restored only if trusted code deserializes
  it and the seal matches (compared in a time that does not depend on where the seals differ), and the schema checks
  that they are the references of its own document and format. Other data restores no references and no permission:
  every external reference that the schema has not resolved raises `PERMISSION-DENIED`, whatever code resolves it,
  before any file is opened.

The class is `final`, and its state, the seal computation and the key are `private:internal`: sandboxed and
restricted code can read none of them, also through the `reflection` module, which applies the language's member
access to such code (see [reflection-caller-privilege.md](reflection-caller-privilege.md)); trusted code can, as it
can read every member (see the storage rule in [module-sandboxing-audit-guide.md](module-sandboxing-audit-guide.md)).
References that sandboxed or restricted code creates are never trusted, so trusted code that serializes them adds no
seal.

## Limits

- The key belongs to the process: data persisted and deserialized in another process reads no files of its external
  references; such a schema is built again from its document.
- The seal covers the references and the permission, not the rest of the document's data.

## Tests

`examples/test/qlib/RestSchemaValidator/SerializedReferenceTrust.qtest` (both formats): data of trusted code reads
its references, also for code restricted from the file system that it lends the schema to; changed, unsealed or
forged data, sealed references of another document or of the other format of the same source,
data that sandboxed code changed, data that restricted code deserializes or copies and data of another
process read no files, which the test proves with a directory in place of the named file; references that sandboxed
or restricted code creates are never sealed; sandboxed and restricted code can neither read nor change the key, call the
seal computation or the comparison, or change the state of references by reflection, by a subclass, by direct access
or through a debugger, and serialized data never holds the key.
