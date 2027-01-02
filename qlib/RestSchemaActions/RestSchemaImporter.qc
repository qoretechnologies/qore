# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaImporter.qc Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! contains all public definitions in the RestSchemaActions module
public namespace RestSchemaActions {
#! An upstream schema document as downloaded, before anything has been done to it
/** The checksum and size describe the <b>unmodified</b> bytes, which is what the next import has to be diffed
    against; a checksum of the pruned artifact would be useless for that.
*/
public hashdecl RestSchemaSourceInfo {
    #! The location the document was read from
    string source;

    #! The document text
    string text;

    #! The SHA-256 checksum of the document as downloaded
    string sha256;

    #! The size in bytes of the document as downloaded
    int size;

    #! Whether the document is JSON rather than YAML
    bool json;

    #! The parsed document
    hash<auto> schema;

    #! The number of paths the document declares
    int paths;

    #! The number of method/path operations the document declares
    int operations;

    #! The number of component schemas the document declares
    int schemas;

    #! The number of webhook event types the document declares
    int webhooks;
}

#! One requested operation, resolved against a source document
/** @ref RestSchemaActions::RestSchemaOperationMatchInfo::normalized "normalized" says whether the document
    spells the path differently from the request.  It matters because a manifest has to use the document's
    own spelling to resolve at run time, so a normalized match is a signal that the manifest needs updating -
    not something to be silently accepted.
*/
public hashdecl RestSchemaOperationMatchInfo {
    #! The HTTP method, upper case
    string method;

    #! The path as requested
    string requested_path;

    #! The path as the document declares it
    string path;

    #! Whether the document spells the path differently from the request
    bool normalized;
}

#! A checked replacement for an upstream object schema's required-property list
public hashdecl RestSchemaRequiredFieldsRepairInfo {
    #! JSON pointer to the object schema to repair
    string pointer;

    #! The exact required list in the reviewed upstream document
    list<string> expected;

    #! Correct required property names; an empty list removes the requirement
    list<string> replacement;
}

#! A checked replacement of an existing schema value
public hashdecl RestSchemaValueRepairInfo {
    #! JSON pointer to the value to replace
    string pointer;
    #! Exact reviewed value, including its type
    auto expected;
    #! Correct value from the vendor's documented contract
    auto replacement;
}

#! Operations kept from another document because the vendor's document does not declare them any more
/** @see @ref RestSchemaActions::RestSchemaNormalizationInfo::retain_operations "retain_operations"

    @since %RestSchemaActions 1.9
*/
public hashdecl RestSchemaRetainedOperationsInfo {
    #! The URL or file path of the document that declares the operations
    string source;

    #! The operations to take from it
    list<hash<SchemaOperationInfo>> operations;
}

#! One declared repair applied to a source document before it is pruned
/** A vendor's description is sometimes <b>incomplete</b> rather than merely unhelpful: it omits something the
    API accepts and the vendor documents elsewhere.  Bitbucket describes \c page and \c pagelen on a shared
    pagination page rather than per endpoint, and declares them on 3 of its 331 operations - so an action
    generated from it cannot ask for the second page of anything.

    That cannot be fixed in a UX overlay: an overlay expresses presentation, and adding a parameter is
    structural.  It is fixed here instead, before pruning, so that:

    - the repair is <b>declared</b>, with a reason, in the application's import spec rather than buried in
      code;
    - it is <b>checked</b>: naming an operation the document does not declare, or a parameter it already
      declares, is an error - so a normalization that upstream has since fixed fails the next import
      instead of quietly staying forever;
    - it is <b>recorded</b> in the committed artifact under \c "x-qore-normalized", so that a reviewer diffing
      the artifact against the upstream document is told why they differ.

    The provenance checksum still describes the unmodified upstream document, because that is the baseline
    the next import has to be diffed against.
*/
public hashdecl RestSchemaNormalizationInfo {
    #! Why the document has to be repaired
    /** Recorded in the artifact; write what the vendor documents and where, so the next person can check
        whether it is still true.
    */
    string reason;

    #! The operations to repair
    list<hash<SchemaOperationInfo>> operations;

    #! Parameters to add, each an OpenAPI parameter object
    *list<hash<auto>> add_parameters;

    #! Parameters to replace, each a complete OpenAPI parameter object matched by \c name
    /** For a parameter the vendor declares, but declares wrongly, in a way no overlay can reach: an
        overlay expresses presentation, and a parameter in the wrong <b>location</b> changes the request.

        Exa declares \c search on \c "POST /v0/websets/preview" as a \c path parameter with
        \c "required: false", on a path that has no \c {search} template variable at all - which is
        not a valid %OpenAPI document, so it does not load.  The description says what it is: a
        boolean saying whether to search for a preview list of items, which is a query parameter.

        Like @ref add_parameters it is <b>checked</b>: naming a parameter the operation does not declare
        is an error, so the repair disappears by failing the next import once upstream corrects the
        document.
    */
    *list<hash<auto>> replace_parameters;

    #! JSON pointers to compositions whose \c "oneOf" is really an \c "anyOf"
    /** \c oneOf means *exactly* one branch matches, and a document that writes it where the branches
        overlap describes a value that can never be valid.  Confluence declares a page body as
        \c "oneOf: [PageBodyWrite, PageNestedBodyWrite]" where neither branch requires anything, so
        <b>every</b> body matches both and every create and update is rejected before it is sent.

        Each pointer names the composition, ex:
        \c "#/components/requestBodies/PageCreateRequest/content/application~1json/schema/properties/body".
        A pointer that does not resolve, or resolves to something with no \c oneOf, is an error - so the
        repair disappears by failing the next import once upstream corrects the document.
    */
    *list<string> relax_oneof;

    #! Repairs incorrect required-property names in an object schema
    /** Every repair checks the old list and verifies the replacement names against the object's
        properties. An upstream correction or another change therefore fails the next import rather
        than being silently overwritten. Cohere's schema, for example, declares text and logprobs
        but requires the obsolete names token and logprob in its LogprobItem response type.
    */
    *list<hash<RestSchemaRequiredFieldsRepairInfo>> replace_required;

    #! Replaces documentation-only path spellings with their actual HTTP paths
    /** Keys name existing paths and values name destination paths with the same number of parameters.
        Parameter names are changed positionally, including their declarations. An existing destination
        may be merged only if all common path-item members agree; duplicate HTTP methods are rejected.
        Mistral's documentation appends fragment labels such as \c "#idOrName" to distinguish
        reference pages; fragments are not part of an HTTP request target. Every rename is checked,
        so a corrected upstream path makes the repair fail instead of silently persisting.
    */
    *hash<string, string> rename_paths;

    #! Checked corrections of existing values, such as a numeric default published as a string
    *list<hash<RestSchemaValueRepairInfo>> replace_values;

    #! Keeps operations that the vendor's document does not declare any more
    /** An operation that is missing in a new document has not necessarily been switched off: vendors also drop
        operations from the description that still work.  Until the vendor says that an operation is gone, it can be
        taken from another document, normally a small local file that was made from the document of the last import.

        The operation is added with everything that it needs:
        - the declarations that it refers to.  One that the vendor's document has with the same name and other
          contents is added with \c "Retained" at the end of its name (and a number, if that name is used as well), so
          that the other operations are not changed
        - the parameters of its path item, and the servers and security requirements that apply to it, where they are
          not the same in the vendor's document; with other servers, it can be imported only if
          @ref RestSchemaActions::RestSchemaImportInfo::server_url "server_url" selects one that it declares

        Like the other repairs it is <b>checked</b>: an operation that the vendor's document declares (again) is an
        error, so that the entry must be removed.  The other document must declare exactly the operations that are
        named, and each of them must be selected for the import.  It is also an error if the two documents have
        different versions of the specification, as the same declaration can have another meaning there.  The report of
        the import names the operations each time, and says so if the vendor's document has another operation with the
        same \c operationId (see @ref RestSchemaImporter::getReport()).

        The entry is applied after the others of the same repair.

        @since %RestSchemaActions 1.9
    */
    *hash<RestSchemaRetainedOperationsInfo> retain_operations;
}

#! Describes one document to import
public hashdecl RestSchemaImportInfo {
    #! A label for the document, used in messages and in the summary
    string name;

    #! The URL or file path to import from
    string source;

    #! The path of the pruned document to write
    string output;

    #! The operations to keep
    list<hash<SchemaOperationInfo>> operations;

    #! Repairs applied to the document before it is pruned
    /** @see @ref RestSchemaActions::RestSchemaNormalizationInfo "RestSchemaNormalizationInfo"
    */
    *list<hash<RestSchemaNormalizationInfo>> normalize;

    #! Selects a fixed server explicitly declared by every selected operation
    /** Operation servers take precedence over path servers, then document servers. The selected server
        becomes the document server and matching local declarations are removed before pruning. Server
        templates and undeclared URLs are rejected; this never redirects an operation to a new server.
    */
    *string server_url;

    #! Write JSON rather than YAML; defaults to the format of the source document
    *bool json;
}

#! The result of importing one document
/** Everything a @c \<App\>SchemaProvenanceInfo record needs is here, plus what the import itself did.

    @see @ref RestSchemaActions::RestSchemaImporter::getProvenance() "RestSchemaImporter::getProvenance()"
*/
public hashdecl RestSchemaImportResultInfo {
    #! The document label
    string name;

    #! The location the document was imported from
    string source;

    #! The SHA-256 checksum of the unmodified upstream document
    string source_sha256;

    #! The size in bytes of the unmodified upstream document
    int source_size;

    #! The date of the import
    date imported;

    #! The number of paths the upstream document declares
    int source_paths;

    #! The number of operations the upstream document declares
    int source_operations;

    #! The number of component schemas the upstream document declares
    int source_schemas;

    #! The number of webhook event types the upstream document declares
    int source_webhooks;

    #! The number of paths kept
    int paths_kept;

    #! The number of operations kept
    int operations_kept;

    #! The number of local references reachable from the kept operations
    int refs_kept;

    #! The path the pruned document was written to, or @ref nothing for a dry run
    *string output;

    #! The size in bytes of the pruned document
    int output_size;

    #! Every requested operation, with the path the document actually declares
    list<hash<RestSchemaOperationMatchInfo>> matches;

    #! The number of operations repaired before pruning
    int normalized_operations = 0;

    #! The operations that repairs kept although the document does not declare them, each as \c "METHOD /path"
    /** @since %RestSchemaActions 1.9
    */
    list<string> retained_operations;

    #! Operations of the document that have the same \c operationId as a retained one, by the retained operation
    /** The vendor has probably moved such an operation to another path.  Both are given as \c "METHOD /path".

        @since %RestSchemaActions 1.9
    */
    hash<string, softlist<string>> moved_operations;

    #! The pruned document
    hash<auto> schema;
}

#! Imports a vendor's REST schema into the pinned, pruned form an application ships
/** An application's actions are generated from a schema <b>committed to the module</b>, never one fetched at
    run time, because an upstream change must not be able to alter the contract of an action that existing
    workflows already call.  Producing that committed artifact is therefore a reviewed, reproducible step:

    1. download a named upstream revision, and record its checksum, size and counts;
    2. prune it to the operations the manifest exports, plus everything they reference;
    3. check the pruned document and write it;
    4. compare the result against the action set the application ships, with
       @ref RestSchemaActions::RestSchemaDrift "RestSchemaDrift";
    5. update the provenance record in the same commit as the schema file.

    This class performs 1-3 and 5 and supplies the numbers 5 needs;
    @ref RestSchemaActions::RestSchemaDrift "RestSchemaDrift" performs 4.  The
    \c tools/rest-schema-import.qr program is the command-line front end.

    @par Why path matching is normalized

    A manifest names an operation by method and path template, and the obvious implementation compares that
    path to the document's own as a string.  That produces <b>false negatives</b>, and they look exactly like an
    operation that has been withdrawn:

    |!What differs|!Example
    |a trailing slash|the document declares \c "/boards/" where the manifest writes \c "/boards"
    |a path-parameter name|the document declares \c "/contacts/{contact_id}" where the manifest writes \c "/contacts/{id}"

    Neither changes the operation: a path parameter's name is scoped to its own operation, and a trailing
    slash is not a distinct resource in any of these documents.  So both are normalized away when resolving,
    and every match that was only reachable through normalization is <b>reported</b> - because the manifest
    still has to be written with the document's own spelling for
    @ref RestSchemaActions::RestSchemaActionSet "RestSchemaActionSet" to resolve it at run time.

    @par Multi-document applications

    An application whose API is split across documents served from different base paths - Xero, for one -
    imports each document separately and ships one
    @ref RestSchemaActions::RestSchemaActionSet "RestSchemaActionSet" per document.  @ref importAll() does the whole set in one call and returns one
    result per document.
*/
public class RestSchemaImporter {
    public {
        #! The document member recording what an import repaired
        /** A vendor extension, so the artifact stays a valid schema; it is what tells a reviewer diffing
            the committed document against the upstream one why they differ.
        */
        const NormalizationMarker = "x-qore-normalized";

        #! The value of the yaml module's \c YAML::ParseCoreSchema parse option
        /** Alias for the bundled YAML parser's core schema option. */
        const YamlParseCoreSchema = YAML::ParseCoreSchema;

        #! The end of the name of a retained declaration whose name the document uses for another one
        const RetainedSuffix = "Retained";

        #! The provenance fields this class can supply
        /** Used by @ref updateProvenanceSource() to decide which members of an application's provenance
            record it owns.  Anything else in that record - Stripe's \c api_version, say - is left alone.
        */
        const ProvenanceFields = (
            "source_url",
            "source_sha256",
            "source_size",
            "imported",
            "source_paths",
            "source_operations",
            "source_schemas",
            "source_webhooks",
        );
    }

    #! Imports one document: download, prune, write
    /** @param doc the document to import
        @param opts import options:
        - \c validate: (default @ref True) parse the text of the pruned document with
          @ref OpenApi3::OpenApi3Loader "OpenApi3Loader" before it is written, so that an artifact that cannot be
          loaded is caught here rather than when the module is next built
        - \c dry_run: (default @ref False) do everything, including the check of the document, except write the file

        @return what was imported and what was kept

        @throw REST-SCHEMA-IMPORT-ERROR a requested operation does not resolve against the document, or
        resolves ambiguously, or a string schema in the pruned document has an enum value that is not a string
        (see @ref checkStringEnums())
        @throw REST-SCHEMA-PRUNE-ERROR pruning failed or produced an invalid document
        @throw PERMISSION-DENIED the source is not a local file, and the pruned document has an external reference; the
        \c validate option makes no difference

        @note nothing is written if an exception is raised for the document: an existing output file stays as it is
    */
    static hash<RestSchemaImportResultInfo> import(hash<RestSchemaImportInfo> doc, *hash<auto> opts) {
        # get_masked_url() gives a source that parse_url() refuses as "<masked>": the user information in it cannot be
        # found reliably (qore#8959)
        on_error rethrow $1.err, sprintf("%s (while importing the %s schema from %y)", $1.desc, doc.name,
            mask_diagnostic_url(doc.source));

        hash<RestSchemaSourceInfo> src = RestSchemaImporter::fetch(doc.source);

        # repairs are applied before anything else looks at the document, so that pruning, resolution and
        # the written artifact all see the same thing
        hash<auto> source_schema = src.schema;
        int normalized_operations = 0;
        # the checksums of the documents that the repairs read, by their source
        hash<string, string> checksums = {};
        if (doc.normalize) {
            source_schema = RestSchemaImporter::normalizeIntern(source_schema, doc.normalize,
                \normalized_operations, \checksums);
        }
        list<string> retained = RestSchemaImporter::getRetainedOperations(doc.normalize);
        hash<string, softlist<string>> moved = RestSchemaImporter::getMovedOperations(source_schema, retained);

        list<hash<RestSchemaOperationMatchInfo>> matches = RestSchemaImporter::resolveOperations(
            source_schema, doc.operations);
        list<hash<SchemaOperationInfo>> resolved = ();
        foreach hash<RestSchemaOperationMatchInfo> m in (matches) {
            resolved += <SchemaOperationInfo>{"method": m.method, "path": m.path};
        }
        foreach string op in (retained) {
            if (!(select resolved, sprintf("%s %s", $1.method.upr(), $1.path) == op)) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation %y is retained by a repair, but not selected for "
                    "the import, so it must be removed from the repair", op);
            }
        }

        if (doc.server_url.val()) {
            source_schema = RestSchemaImporter::selectServer(source_schema, resolved, doc.server_url);
        }
        hash<PruneResultInfo> pruned = RestSchemaPruner::prune(source_schema, resolved);

        # the artifact says how it differs from the document it came from.  This is stamped after pruning
        # because the pruner keeps only what the selected operations reach, and a record of what was
        # repaired is reachable from nothing
        hash<auto> out_schema = pruned.schema;
        RestSchemaImporter::checkStringEnums(out_schema);
        if (doc.normalize) {
            list<auto> applied = ();
            foreach hash<RestSchemaNormalizationInfo> n in (doc.normalize) {
                hash<auto> record = {
                    "reason": n.reason,
                    "operations": (map sprintf("%s %s", $1.method.upr(), $1.path), n.operations),
                    "add_parameters": (map $1.name, n.add_parameters ?? ()),
                    "replace_parameters": (map $1.name, n.replace_parameters ?? ()),
                    "relax_oneof": n.relax_oneof ?? (),
                    "replace_required": n.replace_required ?? (),
                    "rename_paths": n.rename_paths ?? {},
                };
                if (n.replace_values) {
                    record.replace_values = n.replace_values;
                }
                if (n.retain_operations) {
                    # the name without its directory, as the artifact must not depend on where the import was run
                    record.retain_operations = {
                        "source": basename(n.retain_operations.source),
                        "source_sha256": checksums{n.retain_operations.source},
                        "operations": (map sprintf("%s %s", $1.method.upr(), $1.path),
                            n.retain_operations.operations),
                    };
                }
                applied += record;
            }
            out_schema{NormalizationMarker} = applied;
        }

        bool json = exists doc.json ? doc.json : src.json;
        string text = RestSchemaImporter::serialize(out_schema, json);

        # the document is checked before it is written: a file that is left after a refusal would later count as a
        # local document, whose references can name local files.  The loader alone does not refuse every such
        # reference: it leaves one in a discriminator mapping to the validation that needs it
        if (!RestSchemaValidator::RestSchemaExternalReferences::isLocalLocation(doc.source)) {
            RestSchemaImporter::checkNoExternalReferences(out_schema);
        }
        if (opts.validate ?? True) {
            on_error rethrow $1.err, sprintf("%s (the pruned document for %y does not load and was not written; this "
                "is a defect in the import or in the source, not in the application)", $1.desc, doc.output);
            # a loader takes the format from the name of the file if it can
            bool read_json = doc.output =~ /\.json$/i || (json && doc.output !~ /\.yaml$/i);
            # the text comes from the source, so its references do not choose local files
            OpenApi3::OpenApi3Loader::fromString(text, read_json, {"document_location": doc.source});
        }

        if (!opts.dry_run) {
            FileLocationHandler::writeFileToLocation(doc.output, text);
        }

        return <RestSchemaImportResultInfo>{
            "name": doc.name,
            "source": doc.source,
            "source_sha256": src.sha256,
            "source_size": src.size,
            # the day, not the instant: a provenance record says when a revision was taken, and a
            # timestamp there would read as precision the artifact does not have
            "imported": date(now().format("YYYYMMDD")),
            "source_paths": src.paths,
            "source_operations": src.operations,
            "source_schemas": src.schemas,
            "source_webhooks": src.webhooks,
            "paths_kept": pruned.paths_kept,
            "operations_kept": pruned.operations_kept,
            "refs_kept": pruned.refs_kept,
            "output": opts.dry_run ? NOTHING : doc.output,
            "output_size": text.strlen(),
            "matches": matches,
            "normalized_operations": normalized_operations,
            "retained_operations": retained,
            "moved_operations": moved,
            "schema": out_schema,
        };
    }

    #! Returns the other operations that have the same operation ID as a retained one, by the retained operation
    private static hash<string, softlist<string>> getMovedOperations(hash<auto> schema, list<string> retained) {
        hash<string, softlist<string>> rv = {};
        if (!retained) {
            return rv;
        }
        hash<string, list<string>> by_id = {};
        foreach hash<auto> i in (schema.paths.pairIterator()) {
            foreach string method in (RestSchemaPruner::methodsOf(i.value)) {
                auto id = i.value{method}.operationId;
                if (id.typeCode() == NT_STRING) {
                    by_id{id} = (by_id{id} ?? ()) + sprintf("%s %s", method.upr(), i.key);
                }
            }
        }
        foreach list<string> ops in (by_id.iterator()) {
            list<string> others = select ops, !inlist($1, retained);
            if (others) {
                map rv{$1} = others, ops, inlist($1, retained);
            }
        }
        return rv;
    }

    #! Returns the operations that repairs retain, each as \c "METHOD /path"
    private static list<string> getRetainedOperations(*list<hash<RestSchemaNormalizationInfo>> normalizations) {
        list<string> rv = ();
        foreach hash<RestSchemaNormalizationInfo> n in (normalizations) {
            rv += map sprintf("%s %s", $1.method.upr(), $1.path), n.retain_operations.operations ?? ();
        }
        return rv;
    }

    #! Raises an exception if a document has an external reference
    /** This is for a document that comes from a location other than a local file: the loaders read the external
        references of a local file from local files, which such a document may not choose.  Every \c "$ref" string
        and every reference in a discriminator mapping counts, wherever it is.

        @param node the document, or any part of it
        @param path the JSON pointer of \a node, for the error message

        @throw PERMISSION-DENIED the document has an external reference
    */
    private static checkNoExternalReferences(auto node, string path = "#") {
        switch (node.typeCode()) {
            case NT_HASH: {
                foreach hash<auto> i in (node.pairIterator()) {
                    string member = path + "/" + AbstractRestSchemaObject::schemaIdentityToken(i.key);
                    if (i.key == "$ref" && i.value.typeCode() == NT_STRING) {
                        RestSchemaImporter::checkLocalReference(i.value, member);
                    } else if (i.key == "discriminator" && i.value.typeCode() == NT_HASH
                        && i.value.mapping.typeCode() == NT_HASH) {
                        # a bare name is a schema of the document
                        map RestSchemaImporter::checkLocalReference($1.value,
                                member + "/mapping/" + AbstractRestSchemaObject::schemaIdentityToken($1.key)),
                            i.value.mapping.pairIterator(),
                            $1.value.typeCode() == NT_STRING && $1.value =~ /[\/#:]/;
                    }
                    RestSchemaImporter::checkNoExternalReferences(i.value, member);
                }
                break;
            }
            case NT_LIST: {
                foreach auto value in (node) {
                    RestSchemaImporter::checkNoExternalReferences(value, sprintf("%s/%d", path, $#));
                }
                break;
            }
        }
    }

    #! Raises an exception if a reference is not one to a part of the same document
    /** @param ref the reference
        @param path the JSON pointer of the reference, for the error message

        @throw PERMISSION-DENIED the reference is external
    */
    private static checkLocalReference(string ref, string path) {
        if (ref !~ /^#/) {
            throw "PERMISSION-DENIED", sprintf("%s: the external reference %y cannot be imported: the document does "
                "not come from a local file, so it does not choose local files; it was not written", path, ref);
        }
    }

    #! Raises an exception if a string schema declares an enum value that is not a string
    /** A document can only contain such a value if its parser converted the text of a plain YAML scalar to
        another type: Paddle's country code \c PT was once read as a zero duration and written to the pruned
        schema as \c P0D, which then rejected Portugal in every country field.  Checking the pruned document
        before it is written keeps such a conversion from reaching an application.

        @param node the schema, or any part of it
        @param path the JSON pointer of \a node, for the error message

        @throw REST-SCHEMA-IMPORT-ERROR a string schema has an enum value that is not a string

        @since RestSchemaActions 1.0
    */
    static checkStringEnums(auto node, string path = "#") {
        switch (node.typeCode()) {
            case NT_HASH: {
                auto type = node.type;
                bool string_type = type == "string"
                    || (type.typeCode() == NT_LIST && (map $1, type, $1 != "null") == ("string",));
                if (string_type && node."enum".typeCode() == NT_LIST) {
                    foreach auto value in (node."enum") {
                        if (exists value && value.typeCode() != NT_STRING) {
                            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("%s/enum: value %y of a string schema is "
                                "not a string; the document parser converted it from its text", path, value);
                        }
                    }
                }
                foreach hash<auto> i in (node.pairIterator()) {
                    RestSchemaImporter::checkStringEnums(i.value,
                        path + "/" + AbstractRestSchemaObject::schemaIdentityToken(i.key));
                }
                break;
            }
            case NT_LIST: {
                int index = 0;
                foreach auto value in (node) {
                    RestSchemaImporter::checkStringEnums(value, path + "/" + index++);
                }
                break;
            }
        }
    }

    #! Imports every document of a multi-document application
    /** @param docs the documents to import
        @param opts import options; see @ref import()

        @return one result per document, in the order given
    */
    static list<hash<RestSchemaImportResultInfo>> importAll(list<hash<RestSchemaImportInfo>> docs,
            *hash<auto> opts) {
        list<hash<RestSchemaImportResultInfo>> rv = ();
        foreach hash<RestSchemaImportInfo> doc in (docs) {
            rv += RestSchemaImporter::import(doc, opts);
        }
        return rv;
    }

    #! Parses a vendor YAML document
    /** A vendor document is JSON-compatible YAML.  Parsed with the yaml module's default resolution, a plain
        scalar that looks like a Qore date or duration becomes one, so an example timestamp would be written back
        in the local time zone and Paddle's country code \c PT as \c P0D.  The document is therefore parsed with
        the YAML 1.2 core schema supplied by the bundled yaml module.

        @param text the YAML document

        @return the parsed document

        @throw YAML-PARSER-ERROR the document is not valid YAML
        @throw YAML-LIMIT-ERROR the document exceeds the limits for aliases in YAML documents that
        @ref RestSchemaValidator::RestSchemaLoader::getYamlDocumentLimits() "RestSchemaLoader::getYamlDocumentLimits()"
        returns

        @since RestSchemaActions 1.0
    */
    static auto parseYamlDocument(string text) {
        return parse_yaml(text, YamlParseCoreSchema, RestSchemaLoader::getYamlDocumentLimits(text));
    }

    #! Returns the location and value of the first value a JSON-compatible document cannot contain, if any
    /** Dates, durations, binary values and SQL null only come from the yaml module's extended implicit types

        @param node the parsed document, or any part of it
        @param path the JSON pointer of \a node

        @return the JSON pointer and the value, or @ref nothing if every value is JSON-compatible
    */
    static *string findConvertedScalar(auto node, string path = "#") {
        switch (node.typeCode()) {
            case NT_HASH:
                foreach hash<auto> i in (node.pairIterator()) {
                    *string rv = RestSchemaImporter::findConvertedScalar(i.value,
                        path + "/" + AbstractRestSchemaObject::schemaIdentityToken(i.key));
                    if (rv) {
                        return rv;
                    }
                }
                break;
            case NT_LIST: {
                int index = 0;
                foreach auto value in (node) {
                    *string rv = RestSchemaImporter::findConvertedScalar(value, path + "/" + index++);
                    if (rv) {
                        return rv;
                    }
                }
                break;
            }
            case NT_DATE:
            case NT_BINARY:
            case NT_NULL:
                return sprintf("%s: %y", path, node);
        }
    }

    #! Returns @ref True because the bundled yaml module supports the YAML 1.2 core schema
    /** Retained for compatibility with callers checking core schema support.
        @return @ref True
    */
    static bool yamlCoreSchemaSupported() {
        return True;
    }

    #! Downloads a document and describes it
    /** @param source a URL or file path

        @return the document, its checksum and size as downloaded, and its counts

        @throw REST-SCHEMA-IMPORT-ERROR the document is not a hash, or declares no paths
    */
    static hash<RestSchemaSourceInfo> fetch(string source) {
        binary raw = FileLocationHandler::getBinaryFileFromLocation(source);
        # the checksum and size describe the bytes as downloaded, so they are taken before any decoding
        string sha256 = SHA256(raw);
        int size = raw.size();

        string text = binary_to_string(raw, "UTF-8");
        # the format is sniffed rather than taken from the file name: GitHub serves its description as
        # ".json" and Xero as ".yaml", but a vendor is free to serve either under either name, and a
        # document parsed as the wrong format fails in a way that says nothing useful
        bool json = (text =~ x/^\s*(.)/)[0] == "{";

        auto parsed;
        {
            on_error rethrow $1.err, sprintf("%s (while parsing %y as %s)", $1.desc, mask_diagnostic_url(source),
                json ? "JSON" : "YAML");
            parsed = json ? parse_json(text) : RestSchemaImporter::parseYamlDocument(text);
        }
        if (parsed.typeCode() != NT_HASH) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("%y parsed as %s, not as a schema document",
                mask_diagnostic_url(source), parsed.type());
        }
        hash<auto> schema = parsed;
        if (!schema.paths) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("%y declares no paths, so it is not a usable REST "
                "schema; top-level members: %y", mask_diagnostic_url(source), keys schema);
        }

        int operations = 0;
        foreach auto item in (schema.paths.iterator()) {
            if (item.typeCode() == NT_HASH) {
                operations += RestSchemaPruner::methodsOf(item).size();
            }
        }

        return <RestSchemaSourceInfo>{
            "source": source,
            "text": text,
            "sha256": sha256,
            "size": size,
            "json": json,
            "schema": schema,
            "paths": (keys schema.paths).size(),
            "operations": operations,
            "schemas": (keys (schema.components.schemas ?? schema.definitions ?? {})).size(),
            "webhooks": (keys (schema.webhooks ?? schema."x-webhooks" ?? {})).size(),
        };
    }

    #! Applies declared repairs to a document
    /** @param schema the source document; not modified
        @param normalizations the repairs to apply
        @param operations_normalized a reference receiving the number of operations repaired

        @return a new document with the repairs applied

        @throw REST-SCHEMA-IMPORT-ERROR a repair names an operation the document does not declare, or a
        parameter it already declares

        @note A parameter the document already declares is an error rather than a no-op: it means the
        vendor has fixed the omission, so the repair has done its job and must be removed.  Silently
        accepting it would leave a permanent local edit nobody ever revisits.

        @see @ref RestSchemaActions::RestSchemaNormalizationInfo "RestSchemaNormalizationInfo"
    */
    static hash<auto> normalize(hash<auto> schema, list<hash<RestSchemaNormalizationInfo>> normalizations,
            reference<int> operations_normalized) {
        hash<string, string> checksums = {};
        return RestSchemaImporter::normalizeIntern(schema, normalizations, \operations_normalized, \checksums);
    }

    #! Applies declared repairs to a document
    /** @param schema the source document; not modified
        @param normalizations the repairs to apply
        @param operations_normalized a reference receiving the number of operations repaired
        @param checksums a reference receiving the checksum of each document that a repair reads, by its source

        @return a new document with the repairs applied
    */
    private static hash<auto> normalizeIntern(hash<auto> schema,
            list<hash<RestSchemaNormalizationInfo>> normalizations, reference<int> operations_normalized,
            reference<hash<string, string>> checksums) {
        hash<auto> rv = schema;
        foreach hash<RestSchemaNormalizationInfo> n in (normalizations) {
            if (!n.reason.val()) {
                throw "REST-SCHEMA-IMPORT-ERROR", "a schema repair must say why it is being made; the "
                    "reason is written into the artifact for whoever next diffs it against upstream";
            }
            foreach hash<RestSchemaValueRepairInfo> repair in (n.replace_values) {
                auto value = RestSchemaPruner::resolveRef(rv, repair.pointer);
                if (!exists value || value !== repair.expected || repair.expected === repair.replacement) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y expects %y at %y; "
                        "the document has changed or the repair is a no-op and must be reviewed",
                        n.reason, repair.expected, repair.pointer);
                }
                rv = RestSchemaImporter::setAtPath(rv, RestSchemaImporter::getPointerTokens(repair.pointer),
                    repair.replacement);
                ++operations_normalized;
            }
            foreach hash<SchemaOperationInfo> op in (n.operations) {
                string method = op.method.lwr();
                if (!exists rv.paths{op.path}) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y names operation \"%s %s\", "
                        "but the document declares no such path", n.reason, op.method.upr(), op.path);
                }
                if (!exists rv.paths{op.path}{method}) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y names operation \"%s %s\", "
                        "but the document declares only %y for that path", n.reason, op.method.upr(),
                        op.path, RestSchemaPruner::methodsOf(rv.paths{op.path}));
                }
                hash<auto> operation = rv.paths{op.path}{method};
                # a parameter may be declared on the operation or on the path item, and either counts
                hash<string, bool> declared = {};
                foreach auto p in ((rv.paths{op.path}.parameters ?? ()) + (operation.parameters ?? ())) {
                    if (p.typeCode() == NT_HASH && p.name.val()) {
                        declared{p.name} = True;
                    }
                }
                list<auto> add = ();
                foreach hash<auto> p in (n.add_parameters) {
                    if (!p.name.val()) {
                        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y adds a parameter with no "
                            "name", n.reason);
                    }
                    if (declared{p.name}) {
                        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y adds parameter %y to "
                            "\"%s %s\", which already declares it; the document has been fixed upstream, "
                            "so the repair must be removed", n.reason, p.name, op.method.upr(), op.path);
                    }
                    add += p;
                }
                operation.parameters = (operation.parameters ?? ()) + add;
                foreach hash<auto> p in (n.replace_parameters) {
                    if (!p.name.val()) {
                        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y replaces a parameter "
                            "with no name", n.reason);
                    }
                    if (!declared{p.name}) {
                        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y replaces parameter %y "
                            "on \"%s %s\", which does not declare it; the document has been fixed "
                            "upstream, so the repair must be removed", n.reason, p.name,
                            op.method.upr(), op.path);
                    }
                    operation.parameters = map $1.name == p.name ? p : $1, operation.parameters;
                }
                rv.paths{op.path}{method} = operation;
                ++operations_normalized;
            }
            foreach string ptr in (n.relax_oneof) {
                rv = RestSchemaImporter::relaxOneOf(rv, ptr, n.reason);
                ++operations_normalized;
            }
            foreach hash<RestSchemaRequiredFieldsRepairInfo> repair in (n.replace_required) {
                rv = RestSchemaImporter::replaceRequired(rv, repair, n.reason);
                ++operations_normalized;
            }
            foreach hash<auto> rename in (n.rename_paths.pairIterator()) {
                if (!exists rv.paths{rename.key} || rename.key == rename.value) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the path repair %y requires existing source %y "
                        "and a different destination %y", n.reason, rename.key, rename.value);
                }
                list<string> old_names = (rename.key =~ x/\{([^}]+)\}/g) ?? ();
                list<string> new_names = (rename.value =~ x/\{([^}]+)\}/g) ?? ();
                if (!rename.value.startsWith("/") || rename.value =~ /[?#]/
                        || old_names.size() != new_names.size()) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the path repair %y must retain path parameter count "
                        "and produce an absolute HTTP path without a query or fragment", n.reason);
                }
                hash<string, string> names;
                hash<string, bool> seen;
                for (int i = 0; i < old_names.size(); ++i) {
                    if (exists names{old_names[i]} || seen{new_names[i]}) {
                        throw "REST-SCHEMA-IMPORT-ERROR", "path repair parameter names must be unique";
                    }
                    names{old_names[i]} = new_names[i];
                    seen{new_names[i]} = True;
                }
                hash<auto> item = RestSchemaImporter::renamePathParameters(rv.paths{rename.key}, names, rv);
                hash<auto> target = rv.paths{rename.value} ?? {};
                foreach string key in (keys item) {
                    if (exists target{key} && (key =~ /^(get|post|put|patch|delete|head|options|trace)$/
                            || target{key} != item{key})) {
                        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the path repair %y cannot merge conflicting "
                            "member %y into %y", n.reason, key, rename.value);
                    }
                    target{key} = item{key};
                }
                rv.paths{rename.value} = target;
                remove rv.paths{rename.key};
                ++operations_normalized;
            }
            if (n.retain_operations) {
                hash<RestSchemaSourceInfo> src = RestSchemaImporter::fetch(n.retain_operations.source);
                checksums{n.retain_operations.source} = src.sha256;
                rv = RestSchemaImporter::retainOperations(rv, src.schema, n.retain_operations, n.reason);
                operations_normalized += n.retain_operations.operations.size();
            }
        }
        return rv;
    }

    #! Adds operations of another document that the given document does not declare
    /** @param schema the document to add the operations to; not modified
        @param old the document that declares the operations
        @param retain the operations and the source of the other document
        @param reason the reason of the repair, for error messages

        @return a new document with the operations and the declarations that they need

        @throw REST-SCHEMA-IMPORT-ERROR the document declares an operation already, the other document does not declare
        it, or the two documents cannot be combined
    */
    private static hash<auto> retainOperations(hash<auto> schema, hash<auto> old,
            hash<RestSchemaRetainedOperationsInfo> retain, string reason) {
        if (!retain.operations) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y names no operations to retain", reason);
        }
        string source = mask_diagnostic_url(retain.source);
        string version = RestSchemaImporter::getSpecVersion(schema);
        string old_version = RestSchemaImporter::getSpecVersion(old);
        if (version != old_version) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operations of %y, which has version %s "
                "of the specification, but the document has version %s; the operations have to be converted first",
                reason, source, old_version, version);
        }

        # the spellings of each path in the document, by its comparable form
        hash<string, list<string>> by_normal = {};
        foreach string path in (keys schema.paths) {
            string normal = RestSchemaImporter::normalizePath(path);
            by_normal{normal} = (by_normal{normal} ?? ()) + path;
        }

        # the other document has to be made for this purpose: an operation in it that is not named was forgotten
        hash<string, bool> named = map {$1.method.upr() + " " + $1.path: True}, retain.operations;
        foreach hash<auto> i in (old.paths.pairIterator()) {
            *list<string> other = select (map $1.upr() + " " + i.key, RestSchemaPruner::methodsOf(i.value)), !named{$1};
            if (other) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operations of %y, which also declares "
                    "%y; it must declare only the operations that are retained", reason, source, other);
            }
        }

        # the operations to add, each complete without its path item
        list<hash<auto>> added = ();
        hash<string, bool> seen = {};
        foreach hash<SchemaOperationInfo> op in (retain.operations) {
            string method = op.method.lwr();
            string label = sprintf("%s %s", op.method.upr(), op.path);
            if (!exists old.paths{op.path}{method}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", but %y does not "
                    "declare it", reason, label, source);
            }
            string normal = RestSchemaImporter::normalizePath(op.path);
            list<string> spellings = by_normal{normal} ?? ();
            foreach string present in (spellings) {
                if (exists schema.paths{present}{method}) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", but the document "
                        "declares \"%s %s\", so the operation must be removed from the repair", reason, label,
                        op.method.upr(), present);
                }
            }
            if (spellings && !inlist(op.path, spellings)) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", but the document "
                    "spells this path %y; the operation has to have the same spelling", reason, label, spellings[0]);
            }
            string key = method + " " + normal;
            if (seen{key}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\" twice", reason,
                    label);
            }
            seen{key} = True;
            added += {
                "path": op.path,
                "method": method,
                "operation": RestSchemaImporter::getCompleteOperation(schema, old, op, reason),
            };
        }

        # the declarations that the operations need, by the reference that addresses each
        hash<string, auto> needed = {};
        list<auto> nodes = map $1.operation, added;
        while (nodes) {
            hash<string, bool> refs = {};
            RestSchemaPruner::collectRefs(nodes, \refs);
            nodes = ();
            foreach string ref in (keys refs) {
                string target = RestSchemaImporter::getDeclarationReference(ref, reason);
                if (exists needed{target}) {
                    continue;
                }
                auto value = RestSchemaPruner::resolveRef(old, target);
                if (!exists value) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y needs %y, which %y does not declare",
                        reason, target, source);
                }
                needed{target} = value;
                nodes += value;
            }
        }

        # those that have to be renamed: the document has another declaration with this name, or one with the same
        # contents that refers to such a declaration
        hash<string, string> renamed = {};
        foreach hash<auto> i in (needed.pairIterator()) {
            auto present = RestSchemaPruner::resolveRef(schema, i.key);
            if (exists present && present !== i.value) {
                renamed{i.key} = RestSchemaImporter::getRetainedName(i.key, schema, needed);
            }
        }
        bool changed = renamed.val();
        while (changed) {
            changed = False;
            foreach hash<auto> i in (needed.pairIterator()) {
                if (renamed{i.key} || !exists RestSchemaPruner::resolveRef(schema, i.key)) {
                    continue;
                }
                hash<string, bool> refs = {};
                RestSchemaPruner::collectRefs(i.value, \refs);
                foreach string ref in (keys refs) {
                    if (renamed{RestSchemaImporter::getDeclarationReference(ref, reason)}) {
                        renamed{i.key} = RestSchemaImporter::getRetainedName(i.key, schema, needed);
                        changed = True;
                        break;
                    }
                }
            }
        }

        hash<auto!> rv = schema;
        foreach hash<auto> i in (needed.pairIterator()) {
            # one that is not renamed and that the document has is the same there
            if (renamed{i.key} || !exists RestSchemaPruner::resolveRef(schema, i.key)) {
                rv = RestSchemaImporter::addAtPath(rv, RestSchemaImporter::getPointerTokens(renamed{i.key} ?? i.key),
                    RestSchemaImporter::renameReferences(i.value, renamed));
            }
        }
        foreach hash<auto> i in (added) {
            hash<auto!> item = rv.paths{i.path} ?? {};
            item{i.method} = RestSchemaImporter::renameReferences(i.operation, renamed);
            rv = RestSchemaImporter::addAtPath(rv, ("paths", i.path), item);
        }
        return rv;
    }

    #! Returns the reference for a retained declaration that cannot keep its name
    /** @param ref the reference to the declaration in the document that declares it
        @param schema the document that the declaration is added to
        @param needed the declarations that are added, by their references
        @return a reference that neither the document nor another declaration uses
    */
    private static string getRetainedName(string ref, hash<auto> schema, hash<string, auto> needed) {
        # a reference can write a name in more than one form
        hash<string, bool> used = map {RestSchemaImporter::getCanonicalReference($1): True}, keys needed;
        string base = ref + RetainedSuffix;
        string rv = base;
        for (int i = 2; exists RestSchemaPruner::resolveRef(schema, rv)
            || used{RestSchemaImporter::getCanonicalReference(rv)}; ++i) {
            rv = base + i;
        }
        return rv;
    }

    #! Returns a hash with a value added at a path, with the hashes on the way that are missing
    private static hash<auto> addAtPath(*hash<auto> node, list<string> tokens, auto value) {
        # the values can have other types than those that the document has there
        hash<auto!> rv = node ?? {};
        rv{tokens[0]} = tokens.size() == 1
            ? value
            : RestSchemaImporter::addAtPath(rv{tokens[0]}, tokens[1..], value);
        return rv;
    }

    #! Returns an operation of another document with what its path item and that document declare for it
    /** @param schema the document that the operation is added to
        @param old the document that declares the operation
        @param op the operation
        @param reason the reason of the repair, for error messages

        @return the operation, independent of its path item and of the servers and the security of its document

        @throw REST-SCHEMA-IMPORT-ERROR the operation cannot be used in the document
    */
    private static hash<auto> getCompleteOperation(hash<auto> schema, hash<auto> old, hash<SchemaOperationInfo> op,
            string reason) {
        hash<auto> item = old.paths{op.path};
        hash<auto!> rv = item{op.method.lwr()};
        string label = sprintf("%s %s", op.method.upr(), op.path);

        # the operation's own declaration of a parameter replaces that of the path item
        if (item.parameters) {
            hash<string, bool> own = map {RestSchemaImporter::getParameterKey(old, $1): True}, rv.parameters ?? ();
            list<auto> parameters = select item.parameters, !own{RestSchemaImporter::getParameterKey(old, $1)};
            rv.parameters = parameters + (rv.parameters ?? ());
        }
        # the parameters of the path item in the document would apply to the operation as well
        hash<string, bool> declared = map {RestSchemaImporter::getParameterKey(old, $1): True}, rv.parameters ?? ();
        foreach auto p in (schema.paths{op.path}.parameters ?? ()) {
            string key = RestSchemaImporter::getParameterKey(schema, p);
            if (!declared{key}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", but the document "
                    "declares the parameter %y for the whole path, which the operation does not have", reason, label,
                    key);
            }
        }

        # Swagger 2 has one address for all operations
        foreach string key in ("host", "basePath", "schemes") {
            if (schema{key} != old{key}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", whose document has "
                    "another value for %y", reason, label, key);
            }
        }
        # and one list of media types each way for those operations that have none; an empty list means none
        foreach string key in ("consumes", "produces") {
            if (!exists rv{key} && schema{key} != old{key}) {
                rv{key} = old{key} ?? ();
            }
        }
        # a document without servers has the one that it was read from
        if (exists schema.openapi) {
            list<auto> servers = (rv.servers ?? item.servers ?? old.servers) ?* ({"url": "/"},);
            list<auto> present = (schema.paths{op.path}.servers ?? schema.servers) ?* ({"url": "/"},);
            if ((map RestSchemaImporter::getServerAddress($1), servers)
                    != (map RestSchemaImporter::getServerAddress($1), present)) {
                rv.servers = servers;
            }
        }

        # an operation of a document without security requirements has none: an empty list says so
        if (!exists rv.security && old.security != schema.security) {
            rv.security = old.security ?? ();
        }
        foreach auto requirement in (rv.security ?? old.security ?? ()) {
            foreach string name in (keys requirement) {
                auto scheme = old.components.securitySchemes{name} ?? old.securityDefinitions{name};
                if (scheme != (schema.components.securitySchemes{name} ?? schema.securityDefinitions{name})) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains operation \"%s\", which needs the "
                        "security scheme %y; the document does not declare it in the same way", reason, label, name);
                }
            }
        }
        return rv;
    }

    #! Returns the parts of a server declaration that determine the address of a request
    private static hash<auto> getServerAddress(hash<auto> server) {
        return {
            "url": server.url,
            "variables": map {$1.key: {"default": $1.value."default", "enum": $1.value."enum"}},
                (server.variables ?? {}).pairIterator(),
        };
    }

    #! Returns the location and the name that identify a parameter of an operation
    private static string getParameterKey(hash<auto> schema, hash<auto> parameter) {
        hash<auto> p = parameter;
        if (p."$ref") {
            p = RestSchemaPruner::resolveRef(schema, p."$ref") ?? p;
        }
        return sprintf("%s %s", p."in" ?? p."$ref", p.name);
    }

    #! Returns the version of the specification without the patch level
    private static string getSpecVersion(hash<auto> schema) {
        auto version = schema.openapi ?? schema.swagger;
        return (version.toString() =~ x/^([0-9]+\.[0-9]+)/)[0] ?? "unknown";
    }

    #! Returns the members that a local JSON pointer names, decoded
    private static list<string> getPointerTokens(string pointer) {
        list<string> tokens = ();
        foreach string raw in (split("/", pointer.substr(2), False, True)) {
            push tokens, AbstractRestSchemaValidator::decodeReferenceToken(raw);
        }
        return tokens;
    }

    #! Returns a reference with its names in the form that encodeReferenceToken() gives them
    /** One in another file is returned as it is
    */
    private static string getCanonicalReference(string ref) {
        return ref.equalPartial("#/")
            ? "#/" + (map AbstractRestSchemaValidator::encodeReferenceToken($1),
                RestSchemaImporter::getPointerTokens(ref)).join("/")
            : ref;
    }

    #! Returns the reference to the declaration that a reference points to or into
    private static string getDeclarationReference(string ref, string reason) {
        *string rv = (ref =~ x/^(#\/(?:components\/[^\/]+|definitions|parameters|responses)\/[^\/]+)/)[0];
        if (!rv) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y retains an operation that refers to %y; only "
                "references to shared declarations can be retained", reason, ref);
        }
        return rv;
    }

    #! Returns a node in which the references to the given declarations are changed
    private static auto renameReferences(auto node, hash<string, string> renamed) {
        if (!renamed) {
            return node;
        }
        switch (node.typeCode()) {
            case NT_LIST: {
                list<auto> rv = ();
                foreach auto v in (node) {
                    push rv, RestSchemaImporter::renameReferences(v, renamed);
                }
                return rv;
            }
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (node.pairIterator()) {
                    if (i.key == "$ref" && i.value.typeCode() == NT_STRING) {
                        rv{i.key} = RestSchemaImporter::renameReference(i.value, renamed);
                    } else {
                        rv{i.key} = RestSchemaImporter::renameReferences(i.value, renamed);
                    }
                }
                if (node.discriminator.typeCode() == NT_HASH) {
                    rv.discriminator = RestSchemaImporter::getRenamedDiscriminator(node, renamed);
                }
                return rv;
            }
        }
        return node;
    }

    #! Returns the discriminator of a schema in which the references to the given declarations are changed
    private static hash<auto> getRenamedDiscriminator(hash<auto> node, hash<string, string> renamed) {
        hash<auto!> rv = node.discriminator;
        # as in RestSchemaPruner::collectRefs(): the values of the mapping are references too; by the names in them, as
        # a reference can write one name in several ways
        hash<string, bool> mapped = {};
        if (node.discriminator.mapping.typeCode() == NT_HASH) {
            foreach hash<auto> i in (node.discriminator.mapping.pairIterator()) {
                if (i.value.typeCode() == NT_STRING) {
                    string ref = OpenApi3::SchemaObject::getDiscriminatorReference(i.value);
                    mapped{RestSchemaImporter::getCanonicalReference(ref)} = True;
                    string target = RestSchemaImporter::renameReference(ref, renamed);
                    if (target != ref) {
                        rv.mapping{i.key} = target;
                    }
                }
            }
        }
        # the name of an alternative that the mapping does not have is its value, which has to stay the same
        foreach auto alternative in ((node.oneOf ?? ()) + (node.anyOf ?? ())) {
            auto ref = alternative."$ref";
            if (ref.typeCode() != NT_STRING || !renamed{ref}
                    || mapped{RestSchemaImporter::getCanonicalReference(ref)}) {
                continue;
            }
            string name = RestSchemaImporter::getPointerTokens(ref).last();
            if (!exists rv.mapping{name}) {
                rv.mapping{name} = renamed{ref};
            }
        }
        return rv;
    }

    #! Returns a reference, changed if it points to or into one of the given declarations
    private static string renameReference(string ref, hash<string, string> renamed) {
        *string target = (ref =~ x/^(#\/(?:components\/[^\/]+|definitions|parameters|responses)\/[^\/]+)/)[0];
        return target && renamed{target} ? renamed{target} + ref.substr(target.length()) : ref;
    }

    #! Partitions selected operations into a document using their declared fixed server
    /** @param schema the source document; not modified
        @param operations the resolved operations to keep
        @param server_url the literal declared server URL, including its API prefix
        @return a document with matching local servers promoted to the document level
        @throw REST-SCHEMA-IMPORT-ERROR an operation does not declare the server or the URL is a template
    */
    static hash<auto> selectServer(hash<auto> schema, list<hash<SchemaOperationInfo>> operations,
            string server_url) {
        if (!operations || server_url !~ /^https?:\/\/[^\s{}]+$/) {
            throw "REST-SCHEMA-IMPORT-ERROR", "server selection requires operations and a fixed HTTP(S) URL";
        }
        hash<auto> rv = schema;
        foreach hash<SchemaOperationInfo> op in (operations) {
            string method = op.method.lwr();
            if (!exists schema.paths{op.path}{method}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("server selection names missing operation %s %s",
                    op.method, op.path);
            }
            auto servers = schema.paths{op.path}{method}.servers ?? schema.paths{op.path}.servers
                ?? schema.servers;
            bool found = False;
            foreach auto server in (servers) {
                if (server.url == server_url) {
                    found = True;
                    break;
                }
            }
            if (!found) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation %s %s does not declare server %y",
                    op.method, op.path, mask_diagnostic_url(server_url));
            }
            remove rv.paths{op.path}{method}.servers;
            remove rv.paths{op.path}.servers;
        }
        rv.servers = ({"url": server_url},);
        return rv;
    }

    #! Renames path-item and operation parameter declarations, resolving shared references without editing them
    private static hash<auto> renamePathParameters(hash<auto> item, hash<string, string> names, hash<auto> schema) {
        foreach string key in ("parameters", "get", "post", "put", "patch", "delete", "head", "options", "trace") {
            list<auto> params = key == "parameters" ? item.parameters ?? () : item{key}.parameters ?? ();
            if (!params) {
                continue;
            }
            # Build a fresh heterogeneous parameter list: a list containing only $ref objects
            # can have the narrower runtime type list<hash<string>> and cannot hold an inline schema.
            list<hash<auto>> renamed = ();
            foreach hash<auto> original in (params) {
                hash<auto> param = original;
                if (param.'$ref') {
                    param = RestSchemaPruner::resolveRef(schema, param.'$ref');
                }
                if (param.'in' == "path" && exists names{param.name}) {
                    param.name = names{param.name};
                    renamed += param;
                } else {
                    renamed += original;
                }
            }
            if (key == "parameters") {
                item.parameters = renamed;
            } else {
                item{key}.parameters = renamed;
            }
        }
        return item;
    }

    #! Corrects a reviewed required list without changing any declared property
    private static hash<auto> replaceRequired(hash<auto> schema,
            hash<RestSchemaRequiredFieldsRepairInfo> repair, string reason) {
        auto node = RestSchemaPruner::resolveRef(schema, repair.pointer);
        if (node.typeCode() != NT_HASH || node.required.typeCode() != NT_LIST || node.required != repair.expected
                || repair.expected == repair.replacement) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y expects required %y at %y; "
                "the document has changed or the repair is a no-op and must be reviewed",
                reason, repair.expected, repair.pointer);
        }
        hash<string, bool> seen;
        foreach string name in (repair.replacement) {
            if (!exists node.properties{name} || seen{name}) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y requires an undefined or "
                    "duplicate property %y at %y", reason, name, repair.pointer);
            }
            seen{name} = True;
        }
        if (repair.replacement) {
            node.required = repair.replacement;
        } else {
            remove node.required;
        }
        return RestSchemaImporter::setAtPath(schema, RestSchemaImporter::getPointerTokens(repair.pointer), node);
    }

    #! Turns a \c "oneOf" composition into an \c "anyOf" at the given JSON pointer
    /** @param schema the document; not modified
        @param ptr a \c "#/..." pointer naming the composition
        @param reason the repair's reason, for error messages

        @return a new document with the composition relaxed

        @throw REST-SCHEMA-IMPORT-ERROR the pointer does not resolve, or names no \c "oneOf"
    */
    private static hash<auto> relaxOneOf(hash<auto> schema, string ptr, string reason) {
        auto node = RestSchemaPruner::resolveRef(schema, ptr);
        if (!exists node) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y names %y, which the document does "
                "not declare", reason, ptr);
        }
        if (node.typeCode() != NT_HASH || !exists node.oneOf) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the repair %y relaxes the \"oneOf\" at %y, which "
                "declares none; the document has been corrected upstream, so the repair must be removed",
                reason, ptr);
        }
        hash<auto> replacement = node - "oneOf";
        replacement.anyOf = node.oneOf;
        # a pointer is a path of member names; rebuild the document along it, because %Qore hashes are
        # values and a nested assignment through a temporary would be discarded
        return RestSchemaImporter::setAtPath(schema, RestSchemaImporter::getPointerTokens(ptr), replacement);
    }

    #! Returns a copy of a document with the value at a path of member names replaced
    private static auto setAtPath(auto node, list<string> tokens, auto value) {
        if (!tokens) {
            return value;
        }
        string name = tokens[0];
        if (node.typeCode() == NT_LIST) {
            @assert(name =~ /^[0-9]+$/);
            int index = name.toInt();
            @assert(index >= 0 && index < node.size());
            list<auto> rv = ();
            foreach auto entry in (node) {
                push rv, entry;
            }
            rv[index] = RestSchemaImporter::setAtPath(node[index], tokens[1..], value);
            return rv;
        }
        @assert(node.typeCode() == NT_HASH);
        hash<auto!> rv = {};
        foreach hash<auto> entry in (node.pairIterator()) {
            rv{entry.key} = entry.value;
        }
        if (tokens.size() == 1) {
            rv{name} = value;
            return rv;
        }
        rv{name} = RestSchemaImporter::setAtPath(node{name}, tokens[1..], value);
        return rv;
    }

    #! Resolves requested operations against a document, normalizing path spelling
    /** @param schema the source document
        @param operations the operations to resolve

        @return one match per requested operation, in the order given

        @throw REST-SCHEMA-IMPORT-ERROR an operation does not resolve, or its normalized form matches more
        than one declared path

        @note An exact match always wins, so normalization can never redirect an operation that the document
        declares literally.
    */
    static list<hash<RestSchemaOperationMatchInfo>> resolveOperations(hash<auto> schema,
            list<hash<SchemaOperationInfo>> operations) {
        if (!operations) {
            throw "REST-SCHEMA-IMPORT-ERROR", "no operations were selected; importing a schema pruned to "
                "nothing is never intended, so it is an error rather than an empty result";
        }

        # normalized path -> the paths the document declares with that normal form
        hash<string, list<string>> by_normal = {};
        foreach string path in (keys schema.paths) {
            by_normal{RestSchemaImporter::normalizePath(path)} += path;
        }

        list<hash<RestSchemaOperationMatchInfo>> rv = ();
        foreach hash<SchemaOperationInfo> op in (operations) {
            string method = op.method.upr();
            string path = op.path;
            if (!exists schema.paths{path}) {
                string normal = RestSchemaImporter::normalizePath(path);
                *list<string> candidates = by_normal{normal};
                if (!candidates) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation \"%s %s\" was selected, but the "
                        "document declares no such path, with or without normalizing trailing slashes and "
                        "path-parameter names; %d path(s) are declared", method, path,
                        (keys schema.paths).size());
                }
                if (candidates.size() > 1) {
                    throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation \"%s %s\" matches %d declared "
                        "paths once trailing slashes and path-parameter names are normalized: %y; the "
                        "manifest has to name one of them exactly", method, path, candidates.size(),
                        candidates);
                }
                path = candidates[0];
            }
            if (!inlist(method.lwr(), RestSchemaPruner::methodsOf(schema.paths{path}))) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation \"%s %s\" was selected, but the "
                    "document declares only %y for %y", method, op.path,
                    RestSchemaPruner::methodsOf(schema.paths{path}), path);
            }
            rv += <RestSchemaOperationMatchInfo>{
                "method": method,
                "requested_path": op.path,
                "path": path,
                "normalized": path != op.path,
            };
        }
        return rv;
    }

    #! Returns the comparable form of a path template
    /** Removes the two differences that are not differences: a trailing slash, and the <b>name</b> of a path
        parameter, which is scoped to the operation that declares it.

        @param path the path template

        @return the path with any trailing slash removed and every \c "{name}" reduced to \c "{}"
    */
    static string normalizePath(string path) {
        string rv = path;
        # "/" itself is a path, not a trailing slash
        if (rv.length() > 1 && rv[-1] == "/") {
            rv = rv.substr(0, rv.length() - 1);
        }
        rv =~ s/{[^}]*}/{}/g;
        return rv;
    }

    #! Returns the distinct operations a manifest exports
    /** Deduplicated, because a manifest may export one operation as more than one action - see
        @ref RestSchemaActions::RestSchemaActionInfo::variant_of "variant_of" - and pruning the same
        operation twice is not meaningful.

        @param manifest the application's manifest

        @return the distinct method/path pairs, in manifest order
    */
    static list<hash<SchemaOperationInfo>> operationsFromManifest(list<hash<RestSchemaActionInfo>> manifest) {
        hash<string, bool> seen = {};
        list<hash<SchemaOperationInfo>> rv = ();
        foreach hash<RestSchemaActionInfo> info in (manifest) {
            string key = info.method.upr() + " " + info.path;
            if (seen{key}) {
                continue;
            }
            seen{key} = True;
            rv += <SchemaOperationInfo>{"method": info.method, "path": info.path};
        }
        return rv;
    }

    #! Parses operations written as \c "METHOD /path"
    /** Blank lines and \c "#" comments are ignored, so a selection can be kept in a file with notes in it.

        @param specs the operation strings

        @return the parsed operations, in the order given

        @throw REST-SCHEMA-IMPORT-ERROR an entry is not \c "METHOD /path"
    */
    static list<hash<SchemaOperationInfo>> parseOperations(softlist<string> specs) {
        list<hash<SchemaOperationInfo>> rv = ();
        foreach string spec in (specs) {
            string line = spec;
            line =~ s/#.*$//;
            trim line;
            if (!line.val()) {
                continue;
            }
            *list<*string> m = (line =~ x/^([A-Za-z]+)[[:space:]]+(\/\S*)$/);
            if (!m) {
                throw "REST-SCHEMA-IMPORT-ERROR", sprintf("operation %y is not of the form "
                    "\"METHOD /path\"", spec);
            }
            rv += <SchemaOperationInfo>{"method": m[0], "path": m[1]};
        }
        if (!rv) {
            throw "REST-SCHEMA-IMPORT-ERROR", "no operations were given";
        }
        return rv;
    }

    #! Serializes a pruned document
    /** @param schema the document
        @param json write JSON rather than YAML

        @return the serialized document, with a trailing newline

        @note %Qore hashes preserve insertion order and
        @ref RestSchemaActions::RestSchemaPruner "RestSchemaPruner" emits members in the source document's
        own order, so the same input and selection always produce byte-identical output.
    */
    static string serialize(hash<auto> schema, bool json) {
        string rv;
        if (json) {
            rv = make_json(schema, JGF_ADD_FORMATTING);
        } else {
            rv = make_yaml(schema, YAML::BlockStyle);
        }
        if (rv.substr(-1) != "\n") {
            rv += "\n";
        }
        return rv;
    }

    #! Returns the provenance values an import establishes
    /** @param res an import result

        @return the values of the provenance members this class owns, ready to be written into an
        application's \c \<App\>SchemaProvenanceInfo record

        @note \c source_updated is <b>not</b> returned: when the upstream document was last changed is a
        property of the vendor's repository, not of the document, so it has to be recorded by whoever ran
        the import.
    */
    static hash<auto> getProvenance(hash<RestSchemaImportResultInfo> res) {
        return {
            "source_url": res.source,
            "source_sha256": res.source_sha256,
            "source_size": res.source_size,
            "imported": res.imported,
            "source_paths": res.source_paths,
            "source_operations": res.source_operations,
            "source_schemas": res.source_schemas,
            "source_webhooks": res.source_webhooks,
        };
    }

    #! Rewrites the provenance values in an application's schema source
    /** Only the members named in \a values are touched, and only inside the named constant, so an
        application-specific member - Stripe's \c api_version, which has to move with its schema - is left
        exactly as it was.

        @param src the source of the application's \c \<App\>Schema.qc
        @param values the values to write, keyed by member name
        @param const_name the constant holding the provenance record

        @return the rewritten source

        @throw REST-SCHEMA-IMPORT-ERROR the constant was not found, or a member named in \a values is not
        declared in it

        @note A member the record does not declare is an error rather than an addition: writing one would
        produce source that does not compile, and the failure would surface far from here.
    */
    static string updateProvenanceSource(string src, hash<auto> values, string const_name = "Provenance") {
        list<string> lines = split("\n", src, False, True);
        string decl = sprintf("^[[:space:]]*const[[:space:]]+%s[[:space:]]*=", const_name);
        int start = -1;
        foreach int i in (xrange(lines.size())) {
            if (regex(lines[i], decl)) {
                start = i;
                break;
            }
        }
        if (start < 0) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("no %y constant was found in the given source",
                const_name);
        }

        hash<string, bool> written = {};
        int i = start;
        while (++i < lines.size()) {
            # the record ends at the closing "};" at the constant's own indentation or shallower; a nested
            # hash closes with "}," or a deeper "};" and must not end the scan
            if (lines[i] =~ /^[[:space:]]*};[[:space:]]*$/) {
                break;
            }
            *list<*string> m = (lines[i] =~ x/^([[:space:]]*)"([A-Za-z_][A-Za-z0-9_]*)":[[:space:]]*(.*)$/);
            if (!m) {
                continue;
            }
            string name = m[1];
            if (!values.hasKey(name)) {
                continue;
            }
            # keep whatever trailed the value: a comma, and any comment after it
            string tail = m[2];
            string trailer = (tail =~ x/(,[[:space:]]*(?:#.*)?)$/)[0] ?? "";

            # a member's value may be written across several lines - a long URL split into adjacent
            # string literals is ordinary %Qore - so the span to replace runs to the end of the value
            # rather than to the end of the line the member starts on.  Replacing only the first line
            # would leave the continuation behind to concatenate onto the new value, and the record
            # would then hold something that was never right and still compiles.
            int last = i;
            if (!trailer.val()) {
                int j = i;
                while (++j < lines.size()) {
                    # the record ended, so this member was its last one and simply has no trailing comma
                    if (lines[j] =~ /^[[:space:]]*};[[:space:]]*$/) {
                        break;
                    }
                    # the next member starts here, so this one ended without a trailing comma
                    if (lines[j] =~ /^[[:space:]]*"[A-Za-z_][A-Za-z0-9_]*"[[:space:]]*:/) {
                        break;
                    }
                    last = j;
                    *string t = (lines[j] =~ x/(,[[:space:]]*(?:#.*)?)$/)[0];
                    if (t.val()) {
                        trailer = t;
                        break;
                    }
                }
            }

            string replacement = sprintf("%s\"%s\": %s%s", m[0], name,
                RestSchemaImporter::renderValue(values{name}), trailer);
            if (last > i) {
                splice lines, i, last - i + 1, (replacement,);
            } else {
                lines[i] = replacement;
            }
            written{name} = True;
        }

        list<string> missing = ();
        foreach string name in (keys values) {
            if (!written{name}) {
                missing += name;
            }
        }
        if (missing) {
            throw "REST-SCHEMA-IMPORT-ERROR", sprintf("the %y constant does not declare member(s) %y, so "
                "they cannot be updated; declaring them is a source change, not an import", const_name,
                sort(missing));
        }
        return join("\n", lines);
    }

    #! Rewrites the provenance values in an application's schema file
    /** @param path the path of the application's \c \<App\>Schema.qc
        @param values the values to write, keyed by member name
        @param const_name the constant holding the provenance record

        @see @ref updateProvenanceSource()

        @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also when
            the object was lent to it (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    static updateProvenanceFile(string path, hash<auto> values, string const_name = "Provenance") {
        on_error rethrow $1.err, sprintf("%s (while updating the provenance record in %y)", $1.desc, path);
        check_caller_file_access(sprintf("the provenance file %y", path));
        string src = File::readTextFile(path);
        FileLocationHandler::writeFileToLocation(path, RestSchemaImporter::updateProvenanceSource(src, values,
            const_name));
    }

    #! Returns a human-readable summary of an import
    /** @param res the import results

        @return a summary suitable for printing during an import
    */
    static string getReport(softlist<hash<RestSchemaImportResultInfo>> res) {
        string rv = "";
        foreach hash<RestSchemaImportResultInfo> r in (res) {
            rv += sprintf("%s: %s\n", r.name, mask_diagnostic_url(r.source));
            rv += sprintf("  upstream: %d bytes, %d path(s), %d operation(s), %d schema(s), %d webhook(s)\n",
                r.source_size, r.source_paths, r.source_operations, r.source_schemas, r.source_webhooks);
            rv += sprintf("  sha-256:  %s\n", r.source_sha256);
            rv += sprintf("  pruned:   %d bytes, %d path(s), %d operation(s), %d reference(s)\n",
                r.output_size, r.paths_kept, r.operations_kept, r.refs_kept);
            if (r.normalized_operations) {
                rv += sprintf("  repaired: %d declaration(s) before pruning; the artifact records this "
                    "under %y\n", r.normalized_operations, NormalizationMarker);
            }
            if (r.retained_operations) {
                rv += sprintf("  retained: %d operation(s) that the document does not declare; check whether the "
                    "vendor still offers them:\n", r.retained_operations.size());
                foreach string op in (r.retained_operations) {
                    rv += sprintf("    %s%s\n", op, r.moved_operations{op}
                        ? sprintf(" (the document declares %s with the same operationId: the vendor may have moved it)",
                            r.moved_operations{op}.join(", "))
                        : "");
                }
            }
            list<hash<RestSchemaOperationMatchInfo>> norm = ();
            foreach hash<RestSchemaOperationMatchInfo> m in (r.matches) {
                if (m.normalized) {
                    norm += m;
                }
            }
            if (norm) {
                rv += sprintf("  %d operation(s) matched only after normalizing the path; the manifest must "
                    "use the document's spelling:\n", norm.size());
                map rv += sprintf("    %s %s -> %s\n", $1.method, $1.requested_path, $1.path), norm;
            }
            rv += sprintf("  written:  %s\n", r.output ?? "(dry run)");
        }
        return rv;
    }

    #! Renders a value as %Qore source
    /** @param v the value

        @return the value as it would be written in source

        @throw REST-SCHEMA-IMPORT-ERROR the value is of a type this class does not render
    */
    private static string renderValue(auto v) {
        switch (v.typeCode()) {
            case NT_STRING: {
                return sprintf("%y", v);
            }
            case NT_INT: {
                return sprintf("%d", v);
            }
            case NT_BOOLEAN: {
                return v ? "True" : "False";
            }
            case NT_DATE: {
                # an absolute date is written as a %Qore date literal; the time is dropped because these
                # records carry days, and a literal with a time in it reads as false precision
                return v.format("YYYY-MM-DD");
            }
        }
        throw "REST-SCHEMA-IMPORT-ERROR", sprintf("cannot render a value of type %y as %%Qore source",
            v.type());
    }
}
}
