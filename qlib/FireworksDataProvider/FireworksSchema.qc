# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Fireworks AI action catalog

/** FireworksSchema.qc Copyright 2026 Qore Technologies, s.r.o.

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

namespace Priv {
const FireworksModuleDir = get_script_dir();
const FireworksLogo = File::readTextFile(FireworksModuleDir + "/fireworks-ai-logo.svg");
}

public namespace FireworksDataProvider {
#! Provenance of an unmodified upstream document before pruning
public hashdecl FireworksSchemaProvenanceInfo {
    #! Unmodified upstream document URL
    string source_url;
    #! SHA-256 of the upstream bytes before pruning
    string source_sha256;
    #! Upstream byte count
    int source_size;
    #! Import date
    date imported;
    #! Upstream path count
    int source_paths;
    #! Upstream operation count
    int source_operations;
    #! Upstream component schema count
    int source_schemas;
    #! Upstream webhook count
    int source_webhooks;
    #! Upstream API version
    string api_version;
}

#! Loads pinned schemas and shares their immutable action sets
/** Control-plane, upload, text, responses, and messages schemas are separate because their base paths
    differ. Inference sets refer to the control set for account/model dropdowns. No schema is downloaded
    at runtime. Re-import with <tt>tools/rest-schema-import.qr --spec fireworks-import.yaml</tt>.
*/
public class FireworksSchema {
    public {
        const ControlProvenance = <FireworksSchemaProvenanceInfo>{
            "source_url": "https://docs.fireworks.ai/gateway.openapi.yaml",
            "source_sha256": "61db2e52c2763fd7a7d71b9b18bb73c7590c30da33982ed6b106a0891e04cdb4",
            "source_size": 1079866,
            "imported": 2026-12-27,
            "source_paths": 220,
            "source_operations": 311,
            "source_schemas": 614,
            "source_webhooks": 0,
            "api_version": "5.10.0",
        };
        const UploadProvenance = <FireworksSchemaProvenanceInfo>{
            "source_url": "https://docs.fireworks.ai/gateway-extra.openapi.yaml",
            "source_sha256": "f25afc96c7fb5aee9cea53c7b3673962faa2f38796f4a77b3a90fe419d7ba502",
            "source_size": 2525,
            "imported": 2026-12-27,
            "source_paths": 1,
            "source_operations": 1,
            "source_schemas": 1,
            "source_webhooks": 0,
            "api_version": "3.0.359",
        };
        const TextProvenance = <FireworksSchemaProvenanceInfo>{
            "source_url": "https://docs.fireworks.ai/text-completion.openapi.yaml",
            "source_sha256": "7a630358a988d9a3a7d5749ca940fb3f9bed16e435469e13b9452f5395ac0332",
            "source_size": 123264,
            "imported": 2026-12-27,
            "source_paths": 2,
            "source_operations": 2,
            "source_schemas": 44,
            "source_webhooks": 0,
            "api_version": "0.1.0",
        };
        const ResponsesProvenance = <FireworksSchemaProvenanceInfo>{
            "source_url": "https://docs.fireworks.ai/responses.openapi.yaml",
            "source_sha256": "b284d572b9f9fb528e64b0e30590b9b6cbded67a5ad2fa1b80a5da677814e12c",
            "source_size": 25582,
            "imported": 2026-12-27,
            "source_paths": 2,
            "source_operations": 4,
            "source_schemas": 10,
            "source_webhooks": 0,
            "api_version": "0.6.1",
        };
        const MessagesProvenance = <FireworksSchemaProvenanceInfo>{
            "source_url": "https://docs.fireworks.ai/anthropic-messages.openapi.json",
            "source_sha256": "fe057403ec9c4d8e85db4d0439ba4332e3d783304cc2305c07dfc98a16325453",
            "source_size": 85946,
            "imported": 2026-12-27,
            "source_paths": 1,
            "source_operations": 1,
            "source_schemas": 70,
            "source_webhooks": 0,
            "api_version": "1.0.0",
        };
    }
    private:internal {
        #! The ID of the lazy value with the action sets
        /** Built once for every caller as trusted code (qore#7684), and published when it is built, so that the types
            that sandboxed code builds from the schemas on first use are not kept in them (qore#9872)
        */
        static int sets_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \FireworksSchema::buildActionSets());
    }

    #! Returns every action set in dependency order
    /** @return cached action sets
        @throw REST-SCHEMA-ACTION-ERROR a schema or manifest is invalid
    */
    static list<RestSchemaActionSet> getActionSets() {
        hash<string, RestSchemaActionSet> built = DataProvider::DataProviderActionCatalog::getLazyValue(sets_value_id);
        return (built.Control, built.Upload, built.Text, built.Responses, built.Messages);
    }

    #! Builds every action set; only a complete set of them is published
    private:internal static hash<string, RestSchemaActionSet> buildActionSets() {
        hash<string, RestSchemaActionSet> pending;
        pending.Control = new RestSchemaActionSet(FireworksSchema::loadSchema("control"),
            FireworksManifest::ControlManifest, FireworksManifest::ReferenceData,
            NOTHING, NOTHING, RestSchemaActionSet::LazyResponseTypes);
        pending.Upload = new RestSchemaActionSet(FireworksSchema::loadSchema("upload"),
            FireworksManifest::UploadManifest, NOTHING, pending.Control,
            NOTHING, RestSchemaActionSet::LazyResponseTypes);
        pending.Text = new RestSchemaActionSet(FireworksSchema::loadSchema("text"),
            FireworksManifest::TextManifest, NOTHING, pending.Control,
            NOTHING, RestSchemaActionSet::LazyResponseTypes);
        pending.Responses = new RestSchemaActionSet(FireworksSchema::loadSchema("responses"),
            FireworksManifest::ResponsesManifest, FireworksManifest::ResponseReferenceData, pending.Control,
            NOTHING, RestSchemaActionSet::LazyResponseTypes);
        pending.Messages = new RestSchemaActionSet(FireworksSchema::loadSchema("messages"),
            FireworksManifest::MessagesManifest, NOTHING, pending.Control,
            NOTHING, RestSchemaActionSet::LazyResponseTypes);
        return pending;
    }

    #! Returns the action set owning an action
    /** @param action stable action ID
        @return its owning action set
        @throw FIREWORKS-ACTION-ERROR the action is unknown
    */
    static RestSchemaActionSet getActionSet(string action) {
        foreach RestSchemaActionSet aset in (getActionSets()) {
            if (aset.getOperation(action)) {
                return aset;
            }
        }
        throw "FIREWORKS-ACTION-ERROR", sprintf("unknown Fireworks action %y", action);
    }

    private:internal static OpenApi3::OpenApi3Schema loadSchema(string name) {
        return OpenApi3::OpenApi3Loader::fromFile(Priv::FireworksModuleDir + "/fireworks-" + name + "-openapi.yaml");
    }
}
}
