# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore IntercomDataProvider module definition

/*  IntercomSchema.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the IntercomDataProvider module
public namespace IntercomDataProvider {
#! Records where the vendored Intercom schema came from and what it describes
/** The application's actions are generated from a schema committed to this module rather than fetched at
    run time, because an upstream change must not be able to alter the contract of an action that existing
    workflows call.  Updating it is a reviewed step run through \c tools/rest-schema-import.qr.

    @see @ref IntercomDataProvider::IntercomSchema "IntercomSchema"
*/
public hashdecl IntercomSchemaProvenanceInfo {
    #! The URL the schema was imported from
    string source_url;

    #! The SHA-256 checksum of the unmodified upstream document
    string source_sha256;

    #! The size in bytes of the unmodified upstream document
    int source_size;

    #! The date the schema was imported
    date imported;

    #! The number of paths the upstream document declares
    int source_paths;

    #! The number of operations the upstream document declares
    int source_operations;

    #! The number of component schemas the upstream document declares
    int source_schemas;

    #! The number of webhook event types the upstream document declares
    int source_webhooks;

    #! The Intercom API revision this description describes
    /** Not written by the importer.  It is the revision
        @ref IntercomRestClient::IntercomRestClientBase::ApiVersion "ApiVersion" sends with every request,
        and the two must move together: an action generated from this description and sent against another
        revision would be making a request the description does not describe.
    */
    string api_version;
}

#! Loads and holds the vendored Intercom schema
/** The schema is pruned to the exported operations and the transitive closure of everything they
    reference - 21 of the upstream document's 170 paths and 103 of its 342 component schemas, 322 KB of the
    upstream 1.4 MB.  That is not only a size reduction: parsing the full document is a cost not worth
    paying on every data provider construction for an application exporting nineteen operations.

    \c "POST /conversations/{conversation_id}/reply" is deliberately absent.  It is the one action this
    application writes by hand, so no operation selects that path and the pruner drops it; see
    @ref IntercomDataProvider::IntercomReplyConversationDataProvider "IntercomReplyConversationDataProvider".

    @section intercomschema_version The Revision Is the Pin

    Intercom publishes one description per dated API revision, so pinning \c descriptions/2.16 pins the API
    version as well.  The revision is not a property of this document that can be read out of it and
    changed independently: it decides which operations exist and what they accept, and it is sent on every
    request as \c Intercom-Version.  Adopting a newer revision is therefore a re-import of a different
    upstream file, run through \c tools/rest-schema-import.qr with
    \c qlib/IntercomDataProvider/intercom-import.yaml, and \c api_version below moves with it.

    @section intercomschema_repairs What Was Repaired at Import Time

    Three listings - \c "GET /articles", \c "GET /contacts" and \c "GET /help_center/collections" - answer
    Intercom's \c cursor_pages envelope, whose \c next object carries \c per_page and \c starting_after, and
    declare neither as a request parameter.  An overlay cannot add a parameter, so without a repair those
    actions could never ask for a second page.

    The omission is internal to the document rather than an API without paging: \c "GET /conversations"
    returns the *same* \c cursor_pages shape and does declare exactly those two parameters.  So the two
    parameters are added at import time, with that reason recorded in the committed artifact under
    \c x-qore-normalized.  \c "GET /tags", \c "GET /admins" and \c "GET /contacts/{contact_id}/tags" are
    left alone: they answer envelopes with no \c pages object at all, so they are genuinely unpaged.

    The IDs of the contact are declared as a UUID of 24 characters for a new conversation, and as an integer for a new
    note, although they are 24 hexadecimal digits; the import corrects both.

    The schema is parsed once, when the module loads and registers its actions, whose options are derived from
    the requests; each action's output type is built when it is first needed (see
    @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types").
*/
public class IntercomSchema {
    public {
        #! Where the vendored schema came from
        const Provenance = <IntercomSchemaProvenanceInfo>{
            "source_url": "https://raw.githubusercontent.com/intercom/Intercom-OpenAPI/5b910908fe227659f32c6c986b3944c04043e3a8/descriptions/2.16/api.intercom.io.yaml",
            "source_sha256": "812c23ffe93f401b129595577f6562adad67279e116a8bf51eeda7f5fa800473",
            "source_size": 1392309,
            "imported": 2026-12-27,
            "source_paths": 170,
            "source_operations": 238,
            "source_schemas": 342,
            "source_webhooks": 0,
            "api_version": IntercomRestClient::IntercomRestClientBase::ApiVersion,
        };

        #! The name of the vendored schema file, which lives beside this module
        const SchemaFileName = "intercom-openapi.yaml";
    }

    private {
        #! The parsed schema
        static *OpenApi3Schema schema;

        #! The action set built from the schema and the manifest
        static *RestSchemaActionSet action_set;
    }

    private:internal {
        #! The ID of the lazy value of getActionSet() (qore#6843)
        static int action_set_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \IntercomSchema::buildActionSetValue());
        #! The ID of the lazy value of getSchema() (qore#6843)
        static int schema_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \IntercomSchema::buildSchemaValue());
        #! Serializes construction of the schema and the action set
        static Mutex lck();
    }

    #! Returns the parsed vendored schema, parsing it on first use
    static OpenApi3Schema getSchema() {
        return DataProvider::DataProviderActionCatalog::getLazyValue(schema_value_id);
    }

    #! Builds the value of getSchema() from the module's vendored data only, with no input from the caller
    /** Built as a lazy value, on the catalog worker for a sandboxed reader, so that the value that every
        Program shares is not marked as created by the reader (qore#6843; see
        DataProvider::DataProviderActionCatalog::registerLazyValue())
    */
    private static OpenApi3Schema buildSchemaValue() {
        AutoLock al(lck);
        return IntercomSchema::getSchemaIntern();
    }

    #! Returns the action set for the Intercom application, building it on first use
    static RestSchemaActionSet getActionSet() {
        return DataProvider::DataProviderActionCatalog::getLazyValue(action_set_value_id);
    }

    #! Builds the value of getActionSet() from the module's vendored data only, with no input from the caller
    /** Built as a lazy value, on the catalog worker for a sandboxed reader, so that the value that every
        Program shares is not marked as created by the reader (qore#6843; see
        DataProvider::DataProviderActionCatalog::registerLazyValue())
    */
    private static RestSchemaActionSet buildActionSetValue() {
        AutoLock al(lck);
        if (!action_set) {
            action_set = new RestSchemaActionSet(IntercomSchema::getSchemaIntern(),
                IntercomManifest::Manifest, IntercomManifest::ReferenceData,
                NOTHING, NOTHING, RestSchemaActionSet::LazyResponseTypes);
        }
        return action_set;
    }

    #! Returns the path to the vendored schema file
    static string getSchemaPath() {
        return Priv::IntercomModuleDir + DirSep + SchemaFileName;
    }

    #! Returns the parsed schema; the lock must be held
    private static OpenApi3Schema getSchemaIntern() {
        if (!schema) {
            string path = IntercomSchema::getSchemaPath();
            on_error rethrow $1.err, sprintf("%s (while loading the vendored Intercom schema %y)", $1.desc,
                path);
            schema = OpenApi3::OpenApi3Loader::fromFile(path);
        }
        return schema;
    }
}
}
