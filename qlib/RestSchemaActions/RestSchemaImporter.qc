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
        if (doc.normalize) {
            source_schema = RestSchemaImporter::normalize(source_schema, doc.normalize,
                \normalized_operations);
        }

        list<hash<RestSchemaOperationMatchInfo>> matches = RestSchemaImporter::resolveOperations(
            source_schema, doc.operations);
        list<hash<SchemaOperationInfo>> resolved = ();
        foreach hash<RestSchemaOperationMatchInfo> m in (matches) {
            resolved += <SchemaOperationInfo>{"method": m.method, "path": m.path};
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
            "schema": out_schema,
        };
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
                list<string> tokens = ();
                foreach string raw in (split("/", repair.pointer.substr(2), False, True)) {
                    raw =~ s/~1/\//g;
                    raw =~ s/~0/~/g;
                    push tokens, raw;
                }
                rv = RestSchemaImporter::setAtPath(rv, tokens, repair.replacement);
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
        }
        return rv;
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
        list<string> tokens;
        foreach string raw in (split("/", repair.pointer.substr(2), False, True)) {
            raw =~ s/~1/\//g;
            raw =~ s/~0/~/g;
            push tokens, raw;
        }
        return RestSchemaImporter::setAtPath(schema, tokens, node);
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
        # a pointer is a path of member names; rebuild the document along it, because %Qore hashes are
        # values and a nested assignment through a temporary would be discarded
        list<string> tokens = ();
        foreach string raw in (split("/", ptr.substr(2), False, True)) {
            string token = raw;
            token =~ s/~1/\//g;
            token =~ s/~0/~/g;
            tokens += token;
        }
        hash<auto> replacement = node - "oneOf";
        replacement.anyOf = node.oneOf;
        return RestSchemaImporter::setAtPath(schema, tokens, replacement);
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
