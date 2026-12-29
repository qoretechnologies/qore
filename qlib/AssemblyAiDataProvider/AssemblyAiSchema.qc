# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AssemblyAiDataProvider root class definition

/** AssemblyAiSchema.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Installed module resource directory
const AssemblyAiModuleDir = get_script_dir();
}

public namespace AssemblyAiDataProvider {
#! Provenance of a reviewed upstream API description
public hashdecl AssemblyAiSchemaProvenanceInfo {
    #! Public upstream document URL
    string source_url;
    #! SHA-256 of the unmodified upstream bytes
    string source_sha256;
    #! Unmodified document size in bytes
    int source_size;
    #! Snapshot import date
    date imported;
    #! Number of upstream paths, before pruning
    int source_paths;
    #! Number of exported operations
    int exported_operations;
    #! Number of upstream component schemas
    int source_schemas;
}

#! Shared API schemas, parsed and validated during action registration
/** Only committed resources are loaded. The import specification records checked upstream repairs.
    The set is built once, as trusted code, and published only when it is complete, so a failed import cannot
    expose partial state.
*/
public class AssemblyAiSchema {
    public {
        #! Reviewed schema snapshot provenance, keyed by service document
        const hash<string, hash<AssemblyAiSchemaProvenanceInfo>> Provenance = {
            "transcripts": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/openapi.json",
                "source_sha256": "f5b90881ad1ca5fe1cfe80b503fde994644815a684e903911d19162dd811afa3",
                "source_size": 266119, "imported": 2026-12-27,
                "source_paths": 8, "exported_operations": 10,
                "source_schemas": 57,
            },
            "llm-gateway": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/llm-gateway.yaml",
                "source_sha256": "d777240b0e70bfbe06b83d7d7a75c179eb08149689528bae67d52c4a9630176a",
                "source_size": 82083, "imported": 2026-12-27,
                "source_paths": 6, "exported_operations": 3,
                "source_schemas": 58,
            },
            "streaming-token": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/streaming-token.yaml",
                "source_sha256": "6f684a04b82bf5362a0e94b0f045e8c893d21bd16484641d19c759f7781cbbcc",
                "source_size": 9012, "imported": 2026-12-27,
                "source_paths": 1, "exported_operations": 1,
                "source_schemas": 3,
            },
            "voice-agent-token": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/voice-agent-token.yaml",
                "source_sha256": "35146068c5cab8a0f9c2285597a2b5cdf0b01848337c78dca4ed473e59fe7115",
                "source_size": 7218, "imported": 2026-12-27,
                "source_paths": 1, "exported_operations": 1,
                "source_schemas": 3,
            },
            "agents": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/agents.yaml",
                "source_sha256": "b56bd30a60bb995ed6027e6e6a8480ffed08079821fd8e1d9d37d5b32e84c994",
                "source_size": 27885, "imported": 2026-12-27,
                "source_paths": 4, "exported_operations": 8,
                "source_schemas": 24,
            },
            "webhooks": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/webhooks.yaml",
                "source_sha256": "4efb227b11e4cd9b6db07b1666224ffa11ad9b42c7a6f29d862c253fa9d71965",
                "source_size": 7292, "imported": 2026-12-27,
                "source_paths": 2, "exported_operations": 5,
                "source_schemas": 6,
            },
            "sync-api": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/sync-api.yaml",
                "source_sha256": "f53105667fa757b28904906247ac7eed49495a972767510275d7e66552ee6d1e",
                "source_size": 42864, "imported": 2026-12-27,
                "source_paths": 3, "exported_operations": 2,
                "source_schemas": 3,
            },
            "dictation": <AssemblyAiSchemaProvenanceInfo>{
                "source_url": "https://www.assemblyai.com/docs/api-reference/specs/dictation.yaml",
                "source_sha256": "668d5e8a0ad8f3bbc63c5f6af914c7b600731f76475ab0cf3c60990c7dba9f9f",
                "source_size": 38079, "imported": 2026-12-27,
                "source_paths": 3, "exported_operations": 1,
                "source_schemas": 5,
            },
        };
        #! Action manifests in dependency order
        const hash<string, list<hash<RestSchemaActionInfo>>> Manifests = {
            "transcripts": AssemblyAiTranscriptsManifest::Manifest,
            "agents": AssemblyAiAgentsManifest::Manifest,
            "llm-gateway": AssemblyAiLlmGatewayManifest::Manifest,
            "streaming-token": AssemblyAiStreamingTokenManifest::Manifest,
            "voice-agent-token": AssemblyAiVoiceAgentTokenManifest::Manifest,
            "webhooks": AssemblyAiWebhooksManifest::Manifest,
            "sync-api": AssemblyAiSyncApiManifest::Manifest,
            "dictation": AssemblyAiDictationManifest::Manifest,
        };
        #! Companion service for each API document; transcripts use the connection client
        const Services = {
            "transcripts": "",
            "llm-gateway": "llm-gateway",
            "streaming-token": "token",
            "voice-agent-token": "agents-token",
            "agents": "agents",
            "webhooks": "agents",
            "sync-api": "sync",
            "dictation": "dictation",
        };
    }
    private:internal {
        #! The ID of the lazy value with the action sets
        /** Built once for every caller as trusted code (qore#7684), and published when it is built, so that the types
            that sandboxed code builds from the schemas on first use are not kept in them (qore#9872)
        */
        static int action_sets_value_id = DataProvider::DataProviderActionCatalog::registerLazyValue(
            \AssemblyAiSchema::buildActionSets());
    }

    #! Returns every validated action set
    /** @return sets keyed by API document name */
    static hash<string, RestSchemaActionSet> getActionSets() {
        return DataProvider::DataProviderActionCatalog::getLazyValue(action_sets_value_id);
    }

    #! Parses every API document and validates its action set; only a complete set of them is published
    private:internal static hash<string, RestSchemaActionSet> buildActionSets() {
        hash<string, RestSchemaActionSet> parsed = {};
        {
            hash<string, hash<string, hash<RestSchemaReferenceDataInfo>>> refs = {
                "transcripts": AssemblyAiTranscriptsManifest::ReferenceData,
                "agents": AssemblyAiAgentsManifest::ReferenceData,
                "llm-gateway": AssemblyAiLlmGatewayManifest::ReferenceData,
                "streaming-token": AssemblyAiStreamingTokenManifest::ReferenceData,
                "voice-agent-token": AssemblyAiVoiceAgentTokenManifest::ReferenceData,
                "webhooks": AssemblyAiWebhooksManifest::ReferenceData,
                "sync-api": AssemblyAiSyncApiManifest::ReferenceData,
                "dictation": AssemblyAiDictationManifest::ReferenceData,
            };
            foreach string name in (keys Manifests) {
                OpenApi3::OpenApi3Schema schema = OpenApi3::OpenApi3Loader::fromFile(
                    Priv::AssemblyAiModuleDir + "/assemblyai-" + name + "-openapi.json");
                parsed{name} = new RestSchemaActionSet(schema, Manifests{name}, refs{name},
                    (map $1, parsed.iterator()),
                    NOTHING, RestSchemaActionSet::LazyResponseTypes);
            }
        }
        return parsed;
    }

    #! Finds the API document owning an action
    /** @param action stable action ID
        @return document name or @ref nothing
    */
    static *string findDocument(string action) {
        foreach auto entry in (Manifests.pairIterator()) {
            if (select entry.value, $1.action == action) {
                return entry.key;
            }
        }
        return;
    }

    #! Returns an action's schema contract
    /** @param action stable action ID
        @return resolved operation
        @throw ASSEMBLYAI-ACTION-ERROR an unknown action was requested
    */
    static RestSchemaActionOperation getOperationEx(string action) {
        *string doc = findDocument(action);
        if (!doc) {
            throw "ASSEMBLYAI-ACTION-ERROR", sprintf("unknown action %y", action);
        }
        return getActionSets(){doc}.getOperationEx(action);
    }
}
}
