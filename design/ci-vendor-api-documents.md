# CI: the nightly check of the vendors' API documents

Copyright (C) 2026 Qore Technologies, s.r.o.

## Purpose

Many data provider modules generate their actions from a document that the vendor of the API publishes (an OpenAPI
document in most cases).  The module carries the part of the document that it uses, and records the address and the
SHA-256 of the document that it was imported from.  When a vendor changes an API, nothing in Qore changes, so nobody
sees it.  Once a night this check compares every recorded document with the vendor's newest one and reports what a
newer document changes for the actions of the module.

A reported difference does not mean that an action fails: the module keeps sending the requests of the recorded version,
and many vendors serve a version for years.  It means that the module's next import needs a decision.

## What runs

`examples/test/docker_test/check-vendor-api-documents.py`, in the job `vendor-api-documents`:

1. reads the recorded documents from `qlib` (`"source_url"` and the `"source_sha256"` near it in `.qc`, `.qm` and `.json`
   files) and checks them against `examples/test/docker_test/vendor-api-documents.json`;
2. fetches the newest document of each.  An address on `raw.githubusercontent.com` that names a commit is followed on the
   repository's default branch (`HEAD`); every other address is fetched as recorded;
3. compares the SHA-256.  An equal one ends the check of the document;
4. otherwise runs `tools/rest-schema-import.qr --dry-run --drift` with the module's import spec, so with its checked
   repairs, and with the new document as the source.  An operation that the new document does not have ends the importer,
   so such operations are left out and the import is repeated; the comparison reports their actions;
5. leaves out the breaking differences that were reviewed (see below) and reports the others.

The importer runs with the Qore and the modules of the CI image, without a build: the image is often some commits older
than the tree, and the tree's modules may use functions that its library does not have.  A module whose document or
import spec in the image is not the tree's is not compared (`not compared`): the next image has it.

| Result | Meaning | Exit code |
|---|---|---|
| `unchanged`, `compatible`, `known` | no difference; differences that break nothing; only reviewed breaking differences | 0 |
| `checksum only` | changed, and there is no automatic comparison for this format | 0 |
| `breaking` | a new breaking difference, also when the importer refuses the new document | 1 |
| `gone` | the server answers 404 or 410 | 1 |
| `comparison failed` | the importer did not run or finish | 1 |
| `not fetched`, `not compared` | the vendor's server cannot be reached; the image is older than the tree | 69 |

The exit code 69 is a warning in the pipeline (`allow_failure`), and 1 fails it.  The results are also in the artifact
`vendor-api-report.json`.

## The list of documents

`vendor-api-documents.json` has:

- `hosts`: the only hosts that a document is fetched from;
- `documents`: for each document its `module`, its newest address (`url`), and either `spec`, the module's import spec,
  or `manifest`, an expression for its manifest, with `actions`, the expression for its action set (a list when a spec
  imports several parts of the document).  `checksum_only` with a reason stands in their place for a document that the
  importer cannot read;
- `reviewed`: the differences that a person or a worker has read and that stay for now.

The list and the records in `qlib` must have the same documents: a module that records a new address fails
`examples/test/runner/test_check_vendor_api_documents.py` until it is listed.  Google Document AI records no address, only a
revision, so it is not checked.

## Reviewed differences

An entry in `reviewed` has the document (`module`, `url`), the SHA-256 of the version that was read, the `date`, a
`reason`, the `owner` who settles the differences (an issue and its part), the SHA-256 that the module `recorded` and the `differences`, word for word as the check prints them.  A vendor may publish a new version every day, so
an entry holds for its differences in every later version, and a further breaking difference is reported as new.  For an
address that is gone an entry has `"gone": true` instead.

An entry holds only as long as the module records the same document.  Once the module is imported again, a difference that
is still there is reported as new, so nothing stays "known" for good.

After reading the differences, record them and commit the file with the reason:

```
test/docker_test/check-vendor-api-documents.py --only Paddle --owner "qore#10251 part 1" \
    --accept "report types: taken over with the next import"
```

An entry whose differences are no longer there is mentioned in the output and can be removed.  When the new document is
imported into the module, its entries are removed in the same commit.

A document can have several entries, one for each reason.  Each difference of an entry has been compared with the old and
the new document, and the reason says why the module can stay as it is.  What the module sends and reads decides that, not
the schema alone: an action passes a value on that its recorded document does not have, so a new value in an answer
changes nothing for the caller, while an option that the module still sends and the vendor no longer has does.

**A difference that needs a change of the module does not get an entry.**  It stays `breaking` until the module is
changed.  These are open:

| Document | Action | What the module sends |
|---|---|---|
| AssemblyAI `sync-api.yaml` | `transcribe-live-upload` | `config.language_code`; the vendor has only `config.language_codes` now |
| Fireworks `gateway.openapi.yaml` | `create-dataset` | `dataset.transformed.filter`; the vendor removed it |
| Fireworks `gateway.openapi.yaml` | `update-dataset` | `transformed.filter`; the vendor removed it |

The entry of GitLab dates from the introduction of the check, and most breaking differences of its document have none, so
the check reports them.  The document is imported again with part 4 of qore#10251.  That commit removes the entry, which
no longer counts then, and adds entries for what is still different.

An entry of a document that the importer refuses (`(import): ...`) hides whatever else changes in that document, so it is
for a short time only: until the import spec is adapted.

## Documents are data from outside

- Only public documents are fetched, with https, from the listed hosts, also after a redirect; no credentials are sent
  and no vendor's API is called.  Proxy settings of the environment are not used.
- A document has a size limit (64 MiB) and a time limit (120 s for its content; each wait for the server, also for its
  headers, is limited to 30 s, and the job to 30 minutes).  The content of a redirect is not read.
- Each run of the importer ends after 600 s with every process that it started, and writes at most 64 MiB per file.
- There is one attempt per night: a vendor's outage is reported as such and is not retried.
- The importer reads the document from a server on the loopback address, not from a file.  For a document from a local
  file it would read the files that the document's external references name; one from elsewhere is refused when it has
  such a reference (see [rest-schema-external-references.md](rest-schema-external-references.md)).
- The importer runs without the variables of the CI job, which include tokens, and in a temporary directory.
- Nothing from a document is executed or committed.  Its text in the log has no control characters and a limited length.
- An update of a module is a change of its own that a person or a worker makes and reviews.

## The pipeline and its schedule

A schedule on `develop` with the variable `QORE_CI_NIGHTLY=vendor-api`.  The pipeline is named "vendor API documents" and
has only `resolve-qore-test-base-images`, `vendor-api-documents`, `pipeline-passed` and `github-status`; the last two and
the first post no GitHub status in it, as in the nightly pipeline of the security tests
([ci-nightly-security.md](ci-nightly-security.md)).  It needs one CPU for a few minutes, on the runners with the tags
`k8s` and `amd64`.

```
glab api --method POST projects/mirror%2Fqore/pipeline_schedules \
    -f description="nightly vendor API documents" -f ref=develop \
    -f cron="30 3 * * *" -f cron_timezone="Europe/Prague" -f active=true
glab api --method POST projects/mirror%2Fqore/pipeline_schedules/<id>/variables \
    -f key=QORE_CI_NIGHTLY -f value=vendor-api
```

## Tests

- `examples/test/runner/test_check_vendor_api_documents.py` runs the script without network: every result and exit code, the
  limits of a fetch and its redirects against a server on the loopback address, the list against the tree, reviewed
  differences, and the importer's calls against a stand-in.
- `examples/test/qlib/RestSchemaActions/VendorApiDocumentCheck.qtest` compares changed copies of a module's own document with
  the real importer.
- `examples/test/runner/test_ci_nightly_security.py` checks the jobs of each pipeline and the status script.
