# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GitLabDataProvider module definition

/*  GitLabSchema.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the GitLabDataProvider module
public namespace GitLabDataProvider {
#! Records where the vendored GitLab schema came from and what it describes
/** The application's actions are generated from a schema committed to this module rather than fetched at
    run time, because an upstream change must not be able to alter the contract of an action that existing
    workflows call.  Updating it is a reviewed step run through \c tools/rest-schema-import.qr: import a
    named revision, check it against the manifest, and look at what changed.

    @see @ref GitLabDataProvider::GitLabSchema "GitLabSchema"
*/
public hashdecl GitLabSchemaProvenanceInfo {
    #! The URL the schema was imported from
    string source_url;

    #! The SHA-256 checksum of the unmodified upstream document
    string source_sha256;

    #! The size in bytes of the unmodified upstream document
    int source_size;

    #! The GitLab version the upstream document describes
    /** Recorded because GitLab's description is generated from the source of one particular release, so
        the document and the instance it describes move together; an instance older than this may not
        offer everything the actions declare.
    */
    string gitlab_version;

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
}

#! Loads and holds the vendored GitLab schema
/** The schema is pruned to the exported operations and the transitive closure of everything they
    reference.  That is not only a size reduction: the full upstream document is 5.6 MiB describing 1458
    paths and 1987 operations, and parsing it takes several seconds, which is not a cost worth paying on
    every data provider construction when only 68 operations feed the generated actions.

    Only 80 of 1279 component schemas survive pruning - a much sharper reduction than Paddle's or Stripe's,
    because GitLab's description inlines most response shapes rather than referencing shared entity types.

    @section gitlabschema_generated Why This Document

    GitLab <b>generates</b> this description from its own API source (\c lib/tasks/gitlab/openapi/v3.rake)
    and publishes it in the same repository as the code, so it cannot silently lag the API the way a
    hand-maintained description does.  It is also the same source the Swagger 2.0 document the superseded
    TypeScript application vendored was generated from, which is why every action ID carries over
    unchanged.

    @section gitlabschema_defect One Operation Is Not Generated From This Schema

    GitLab 19.8 describes the JSON body for creating a commit, including the list of changes and
    the option to allow an empty commit. The provider keeps the typed file changes and reference data
    of @ref GitLabDataProvider::GitLabCreateCommitDataProvider "GitLabCreateCommitDataProvider".

    The schema is parsed once, when the module loads and registers its actions, whose options are derived from
    the requests; each action's output type is built when it is first needed (see
    @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types").
*/
public class GitLabSchema {
    public {
        #! Where the vendored schema came from
        const Provenance = <GitLabSchemaProvenanceInfo>{
            "source_url": "https://gitlab.com/gitlab-org/gitlab/-/raw/master/doc/api/openapi/openapi_v3.yaml",
            "source_sha256": "223e01ded8f993e1e35f5429bd2db3b26a549bc0ca6e8ff92c7ec0de1afdd39b",
            "source_size": 5859577,
            "gitlab_version": "19.8",
            "imported": 2026-12-27,
            "source_paths": 1458,
            "source_operations": 1987,
            "source_schemas": 1279,
            "source_webhooks": 0,
        };

        #! The name of the vendored schema file, which lives beside this module
        const SchemaFileName = "gitlab-openapi.yaml";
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
            \GitLabSchema::buildActionSetValue());
        #! The ID of the lazy value of getSchema() (qore#6843)
        static int schema_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \GitLabSchema::buildSchemaValue());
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
        return GitLabSchema::getSchemaIntern();
    }

    #! Returns the action set for the GitLab application, building it on first use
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
            action_set = new RestSchemaActionSet(GitLabSchema::getSchemaIntern(), GitLabManifest::Manifest,
                GitLabManifest::ReferenceData,
                NOTHING, NOTHING, RestSchemaActionSet::LazyResponseTypes);
        }
        return action_set;
    }

    #! Returns the path to the vendored schema file
    static string getSchemaPath() {
        return Priv::GitLabModuleDir + DirSep + SchemaFileName;
    }

    #! Returns the parsed schema; the lock must be held
    private static OpenApi3Schema getSchemaIntern() {
        if (!schema) {
            string path = GitLabSchema::getSchemaPath();
            on_error rethrow $1.err, sprintf("%s (while loading the vendored GitLab schema %y)", $1.desc,
                path);
            schema = OpenApi3::OpenApi3Loader::fromFile(path);
        }
        return schema;
    }
}
}
