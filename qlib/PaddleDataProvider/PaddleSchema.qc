# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore PaddleDataProvider module definition

/*  PaddleSchema.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the PaddleDataProvider module
public namespace PaddleDataProvider {
#! Records where the vendored Paddle schema came from and what it describes
/** The application's actions are generated from a schema committed to this module rather than fetched at
    run time, because an upstream change must not be able to alter the contract of an action that existing
    workflows call.  Updating it is a reviewed step: import a named revision, check it against the manifest,
    and look at what changed.

    @see @ref PaddleDataProvider::PaddleSchema "PaddleSchema"
*/
public hashdecl PaddleSchemaProvenanceInfo {
    #! The URL the schema was imported from
    string source_url;

    #! The SHA-256 checksum of the unmodified upstream document
    string source_sha256;

    #! The size in bytes of the unmodified upstream document
    int source_size;

    #! The date the upstream document was last changed
    date source_updated;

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

#! Loads and holds the vendored Paddle schema
/** The schema is pruned to the exported operations and the transitive closure of everything they reference.
    That is not only a size reduction: the full upstream document is 7.9 MB and takes around a second to
    parse, which is not a cost worth paying on every data provider construction for an application exposing
    a couple of dozen operations.  253 of 607 component schemas survive pruning, because Paddle's entity
    types reference each other heavily.

    The schema is parsed once, when the module loads and registers its actions, whose options are derived from
    the requests; each action's output type is built when it is first needed (see
    @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types").
*/
public class PaddleSchema {
    public {
        #! Where the vendored schema came from
        const Provenance = <PaddleSchemaProvenanceInfo>{
            "source_url": "https://raw.githubusercontent.com/PaddleHQ/paddle-openapi/c8207382fa0fa660620a02a23a6a2806ae8894fb/v1/openapi.yaml",
            "source_sha256": "bbc0c72039c8235659bf536271952cde67be512f32a31e95873fccd49b9793ef",
            "source_size": 7937575,
            "source_updated": 2026-10-26,
            "imported": 2026-12-27,
            "source_paths": 87,
            "source_operations": 126,
            "source_schemas": 607,
            "source_webhooks": 56,
        };

        #! The name of the vendored schema file, which lives beside this module
        const SchemaFileName = "paddle-openapi.yaml";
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
            \PaddleSchema::buildActionSetValue());
        #! The ID of the lazy value of getSchema() (qore#6843)
        static int schema_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \PaddleSchema::buildSchemaValue());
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
        return PaddleSchema::getSchemaIntern();
    }

    #! Returns the action set for the Paddle application, building it on first use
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
            action_set = new RestSchemaActionSet(PaddleSchema::getSchemaIntern(), PaddleManifest::Manifest,
                PaddleManifest::ReferenceData,
                NOTHING, NOTHING, RestSchemaActionSet::LazyResponseTypes);
        }
        return action_set;
    }

    #! Returns the path to the vendored schema file
    static string getSchemaPath() {
        return Priv::PaddleModuleDir + DirSep + SchemaFileName;
    }

    #! Returns the parsed schema; the lock must be held
    private static OpenApi3Schema getSchemaIntern() {
        if (!schema) {
            string path = PaddleSchema::getSchemaPath();
            on_error rethrow $1.err, sprintf("%s (while loading the vendored Paddle schema %y)", $1.desc, path);
            schema = OpenApi3::OpenApi3Loader::fromFile(path);
        }
        return schema;
    }
}
}
