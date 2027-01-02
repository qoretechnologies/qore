# -*- mode: qore; indent-tabs-mode: nil -*-

/*  AbstractModelRegistryBackend.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main QoreModelRegistry namespace
public namespace QoreModelRegistry {

#! Hash describing how a model artifact is stored
/** The artifact reference supports extensibility for future storage backends
    (e.g., object store) by using a type discriminator.

    @since QoreModelRegistry 1.0.0
*/
public hashdecl ArtifactRef {
    #! Storage type: "inline" for blob storage, "objectstore" for future object store support
    string type = "inline";
    #! Size of the artifact in bytes
    int size;
    #! SHA-256 checksum of the artifact for integrity verification
    string checksum;
    #! Object store bucket (only for type "objectstore")
    *string bucket;
    #! Object store key (only for type "objectstore")
    *string key;
}

#! Hash describing a named artifact in a model package
/** A model version can contain multiple named artifacts: the primary model,
    tokenizer files, framework configuration, weights, and execution metadata.

    @since QoreModelRegistry 1.0.0
*/
public hashdecl ModelArtifactInfo {
    #! Stable artifact name within the version, for example "model" or "tokenizer.json"
    string name;
    #! Artifact role: "model", "tokenizer", "config", "weights", "manifest", etc.
    string role = "model";
    #! Artifact format: "qml", "onnx", "json", "safetensors", "pytorch-pickle", etc.
    string format;
    #! Artifact size in bytes
    int size;
    #! Optional SHA-256 checksum
    *string checksum;
    #! Whether the artifact can be inspected without executing code
    bool safe_to_parse = False;
    #! Whether this artifact can be executed locally by Qore
    bool executable = False;
    #! Optional storage reference for remote/object-store backends
    *hash<ArtifactRef> artifact_ref;
    #! Optional backend-specific path or object key hint
    *string path_hint;
    #! Optional free-form metadata extracted from or associated with the artifact
    *hash<auto> metadata;
}

#! Hash describing a tokenizer companion package
/** @since QoreModelRegistry 1.0.0
*/
public hashdecl TokenizerArtifactInfo {
    #! Name of the tokenizer.json artifact, if present
    *string tokenizer_json;
    #! Name of the tokenizer_config.json artifact, if present
    *string tokenizer_config_json;
    #! Name of the special_tokens_map.json artifact, if present
    *string special_tokens_map_json;
    #! Name of the generation_config.json artifact, if present
    *string generation_config_json;
    #! Maximum model/tokenizer sequence length if known
    *int model_max_length;
    #! Whether a chat template is available
    bool has_chat_template = False;
    #! Optional special-token IDs and values
    *hash<auto> special_tokens;
}

#! Hash describing how a model version can be executed
/** @since QoreModelRegistry 1.0.0
*/
public hashdecl ModelExecutionInfo {
    #! Runtime identifier: "qore-ml", "onnxruntime", "external-http", "metadata-only"
    string runtime = "metadata-only";
    #! Task identifier, for example "raw", "embedding", "reranker", or "sequence-classification"
    *string task;
    #! Whether Qore can execute this version in-process
    bool local_executable = False;
    #! Name of the primary artifact used by this runtime
    *string entry_artifact;
    #! Structured execution plan metadata used by task-aware processors
    *hash<auto> plan;
    #! Optional preprocessing contract metadata
    *hash<auto> preprocess;
    #! Optional postprocessing contract metadata
    *hash<auto> postprocess;
    #! Optional list of required Qore modules or external capabilities
    list<string> requires = ();
    #! Optional input schema/tensor metadata
    *hash<auto> input_schema;
    #! Optional output schema/tensor metadata
    *hash<auto> output_schema;
    #! Optional runtime configuration
    *hash<auto> config;
    #! Optional device-buffer binding policy for GPU/accelerator execution providers
    /** Mirrors @ref Qore::ML::OnnxDeviceBindingConfig fields (\c enabled,
        \c default_output_device, \c allow_host_fallback, \c materialize_outputs,
        \c require_zero_copy_inputs, \c require_zero_copy_outputs). When present it is
        propagated into the ONNX session's \c device_binding policy as the version is
        loaded for execution, so device-capable providers (e.g. CUDA) can keep tensors
        resident on the device. CPU-only execution remains the default; this block is
        ignored for CPU output memory.

        @since QoreModelRegistry 1.0.0
    */
    *hash<auto> device_binding;
    #! Compact actionable execution diagnostics summary
    *hash<auto> diagnostics;
}

#! Hash describing a model version's metadata
/** @since QoreModelRegistry 1.0.0
*/
public hashdecl ModelVersionInfo {
    #! Unique version identifier
    string version_id;
    #! Model name
    string name;
    #! Algorithm class name (e.g., "KMeans", "LinearRegression")
    string algorithm;
    #! ISO-8601 timestamp of registration
    string created;
    #! Optional description
    *string description;
    #! Optional performance metrics
    *hash<auto> metrics;
    #! Tags applied to this version
    list<string> tags = ();
    #! Size of the serialized model in bytes
    int file_size;
    #! Serialization format: "qml", "onnx", "json"
    string format;
    #! Optional hash identifying training data
    *string training_data_hash;
    #! Tenant identifier (present only in multi-tenant registries)
    *string tenant_id;
    #! Artifact storage reference
    *hash<ArtifactRef> artifact_ref;
    #! Optional version-level configuration (e.g., tokenizer config for ONNX models)
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> config;
    #! Source framework name, for example "qore", "onnx", "pytorch", or "huggingface"
    /** @since QoreModelRegistry 1.0.0
    */
    *string framework;
    #! Version artifact kind: "executable", "source", "weights-only", "tokenizer-only", "metadata-only", or "external-runtime"
    /** @since QoreModelRegistry 1.0.0
    */
    *string artifact_kind;
    #! Preferred runtime: "qore-ml", "onnxruntime", "external-http", or "metadata-only"
    /** @since QoreModelRegistry 1.0.0
    */
    *string runtime;
    #! Model task identifier, for example "raw", "embedding", "reranker", or "sequence-classification"
    /** @since QoreModelRegistry 1.0.0
    */
    *string task;
    #! ONNX opset version, when known
    /** @since QoreModelRegistry 1.0.0
    */
    *int opset;
    #! Producer framework/tool metadata, when known
    /** @since QoreModelRegistry 1.0.0
    */
    *string producer;
    #! Minimum ONNX Runtime version required by deployment policy, when declared
    /** @since QoreModelRegistry 1.0.0
    */
    *string minimum_onnxruntime_version;
    #! ONNX input tensor contract, when known
    /** @since QoreModelRegistry 1.0.0
    */
    *list<hash<auto>> inputs;
    #! ONNX output tensor contract, when known
    /** @since QoreModelRegistry 1.0.0
    */
    *list<hash<auto>> outputs;
    #! Dynamic-axis metadata keyed by tensor name, when known
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> dynamic_axes;
    #! ONNX external-data artifact names required by the entry artifact
    /** @since QoreModelRegistry 1.0.0
    */
    *list<string> external_data;
    #! Version-level preprocessing contract metadata
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> preprocess;
    #! Version-level postprocessing contract metadata
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> postprocess;
    #! ONNX Runtime provider deployment diagnostics and policy metadata
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> providers;
    #! ONNX validation diagnostics recorded at package registration time
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> validation;
    #! Compact actionable ONNX/package diagnostics summary
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> diagnostics;
    #! Benchmark metadata supplied by deployment tooling or registry callers
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<auto> benchmarks;
    #! Golden input/output vectors supplied for deployment validation
    /** @since QoreModelRegistry 1.0.0
    */
    *list<hash<auto>> golden_vectors;
    #! True if this version can be executed locally by Qore
    /** @since QoreModelRegistry 1.0.0
    */
    bool executable = True;
    #! Safety classification: "safe", "safe-metadata", "trusted-only", "unsafe-pickle", or "unknown"
    /** @since QoreModelRegistry 1.0.0
    */
    string safety = "safe";
    #! Named artifacts in this model package
    /** @since QoreModelRegistry 1.0.0
    */
    list<hash<ModelArtifactInfo>> artifacts = ();
    #! Execution plan metadata
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<ModelExecutionInfo> execution;
    #! Tokenizer companion metadata
    /** @since QoreModelRegistry 1.0.0
    */
    *hash<TokenizerArtifactInfo> tokenizer;
    #! Optimized ONNX/ORT deployment artifacts derived from named artifacts
    /** @since QoreModelRegistry 1.0.0
    */
    list<hash<ModelArtifactInfo>> optimized_artifacts = ();
    #! Quantized ONNX deployment artifacts derived from named artifacts
    /** @since QoreModelRegistry 1.0.0
    */
    list<hash<ModelArtifactInfo>> quantized_artifacts = ();
}

#! Options for pruning model versions
/** @since QoreModelRegistry 1.0.0
*/
public hashdecl PruneOptions {
    #! If True, preserve versions that have tags even if they are older (default True)
    bool keep_tagged = True;
    #! Number of most recent versions to always keep (default 5)
    int keep_latest = 5;
}

#! Abstract backend interface for model registry storage
/** Concrete implementations provide storage for model artifacts and metadata.
    All operations are scoped by tenant_id when provided.

    Available implementations:
    - @ref FilesystemBackend — stores models on the local filesystem
    - @ref DatabaseBackend — stores models in a database via SqlUtil
    - @ref RestBackend — stores models via a REST API

    @since QoreModelRegistry 1.0.0
*/
public class AbstractModelRegistryBackend {
    public {
        #! The highest number of characters in a format
        /** @since QoreModelRegistry 1.5
        */
        const MaxFormatLength = 50;
    }

    private {
        #! Optional tenant ID for multi-tenant deployments
        *string tenant_id;
    }

    #! Creates a backend with optional tenant scoping
    /** @param tenant_id optional tenant identifier; when provided, all operations
        are scoped to this tenant
    */
    constructor(*string tenant_id) {
        if (exists tenant_id) {
            # Validate tenant_id: only allow safe characters
            AbstractModelRegistryBackend::validateTenantId(tenant_id);
            self.tenant_id = tenant_id;
        }
    }

    #! Registers a new model version with its serialized artifact
    /** @param name the model name
        @param artifact the serialized model binary data
        @param metadata a hash with the following keys:
        - \c version_id (required): unique version identifier
        - \c algorithm: algorithm class name
        - \c description: optional description
        - \c metrics: optional hash of performance metrics
        - \c tags: optional list of string tags
        - \c training_data_hash: optional hash identifying training data
        - \c format: serialization format, for example "qml", "onnx", or "json"; see @ref validateFormat()
        - \c file_size: size of the artifact in bytes

        @return the version ID string

        @throw ML-REGISTRY-ERROR the model has a version with this ID already, or the version cannot be registered

        @note Since QoreModelRegistry 1.5, @ref FilesystemBackend refuses an ID that the model has already
    */
    abstract string registerVersion(string name, binary artifact,
        hash<ModelVersionInfo> metadata);

    #! Loads a model artifact by name and version
    /** @param name the model name
        @param version_id the version to load

        @return the serialized model binary data

        @throw ML-REGISTRY-ERROR if the model or version is not found
    */
    abstract binary loadArtifact(string name, string version_id);

    #! Registers a named artifact for an existing model version
    /** Default implementation rejects the operation. Backends with package
        support override this method.

        @param name the model name
        @param version_id the version ID
        @param artifact_name the stable artifact name
        @param artifact the artifact binary payload
        @param metadata artifact metadata

        @throw ML-REGISTRY-ERROR if named artifacts are not supported by this backend

        @since QoreModelRegistry 1.0.0
    */
    nothing registerNamedArtifact(string name, string version_id, string artifact_name,
            binary artifact, hash<ModelArtifactInfo> metadata) {
        throw "ML-REGISTRY-ERROR",
            sprintf("backend %y does not support named model artifacts",
                self.className());
    }

    #! Loads a named artifact by model/version/artifact name
    /** The default implementation maps artifact name "model" to the legacy
        single-artifact loader and rejects all other names.

        @param name the model name
        @param version_id the version ID
        @param artifact_name the artifact name

        @return the artifact binary payload

        @since QoreModelRegistry 1.0.0
    */
    binary loadNamedArtifact(string name, string version_id, string artifact_name) {
        if (artifact_name == "model") {
            return loadArtifact(name, version_id);
        }
        throw "ML-REGISTRY-ERROR",
            sprintf("artifact '%s' not found for model '%s' version '%s'",
                artifact_name, name, version_id);
    }

    #! Lists named artifacts for a model version
    /** The default implementation synthesizes the legacy single artifact from
        version metadata.

        @param name the model name
        @param version_id the version ID

        @return list of artifact metadata hashes

        @since QoreModelRegistry 1.0.0
    */
    list<hash<ModelArtifactInfo>> listArtifacts(string name, string version_id) {
        hash<ModelVersionInfo> meta = getVersionMetadata(name, version_id);
        if (meta.artifacts) {
            return meta.artifacts;
        }
        return (<ModelArtifactInfo>{
            "name": "model",
            "role": "model",
            "format": meta.format,
            "size": meta.file_size,
            "safe_to_parse": meta.format == "qml" || meta.format == "onnx",
            "executable": meta.format == "qml" || meta.format == "onnx",
        },);
    }

    #! Returns package manifest metadata for a model version
    /** @param name the model name
        @param version_id the version ID

        @return version metadata plus named artifact and execution metadata

        @since QoreModelRegistry 1.0.0
    */
    hash<ModelVersionInfo> getVersionManifest(string name, string version_id) {
        return getVersionMetadata(name, version_id);
    }

    #! Normalizes model version metadata after JSON or REST decoding
    /** JSON and REST transports preserve hash contents but not Qore hashdecl
        types. This helper restores nested typed metadata before backend
        implementations return @ref ModelVersionInfo values.

        @param meta decoded version metadata

        @return typed version metadata

        @since QoreModelRegistry 1.0.0
    */
    static hash<ModelVersionInfo> normalizeVersionInfo(hash<auto> meta) {
        *hash<ArtifactRef> artifact_ref;
        if (exists meta.artifact_ref) {
            auto raw_artifact_ref = remove meta.artifact_ref;
            if (raw_artifact_ref) {
                artifact_ref = cast<hash<ArtifactRef>>(raw_artifact_ref);
            }
        }
        *list<hash<ModelArtifactInfo>> artifacts;
        bool has_artifacts = False;
        if (exists meta.artifacts) {
            artifacts = AbstractModelRegistryBackend::normalizeArtifactInfos(remove meta.artifacts);
            has_artifacts = True;
        }
        *list<hash<ModelArtifactInfo>> optimized_artifacts;
        bool has_optimized_artifacts = False;
        if (exists meta.optimized_artifacts) {
            optimized_artifacts = AbstractModelRegistryBackend::normalizeArtifactInfos(
                remove meta.optimized_artifacts);
            has_optimized_artifacts = True;
        }
        *list<hash<ModelArtifactInfo>> quantized_artifacts;
        bool has_quantized_artifacts = False;
        if (exists meta.quantized_artifacts) {
            quantized_artifacts = AbstractModelRegistryBackend::normalizeArtifactInfos(
                remove meta.quantized_artifacts);
            has_quantized_artifacts = True;
        }
        *hash<ModelExecutionInfo> execution;
        if (exists meta.execution) {
            auto raw_execution = remove meta.execution;
            if (raw_execution) {
                execution = cast<hash<ModelExecutionInfo>>(raw_execution);
            }
        }
        *hash<TokenizerArtifactInfo> tokenizer;
        if (exists meta.tokenizer) {
            auto raw_tokenizer = remove meta.tokenizer;
            if (raw_tokenizer) {
                tokenizer = cast<hash<TokenizerArtifactInfo>>(raw_tokenizer);
            }
        }
        hash<ModelVersionInfo> rv = cast<hash<ModelVersionInfo>>(meta);
        if (artifact_ref) {
            rv.artifact_ref = artifact_ref;
        }
        if (has_artifacts) {
            rv.artifacts = artifacts;
        }
        if (has_optimized_artifacts) {
            rv.optimized_artifacts = optimized_artifacts;
        }
        if (has_quantized_artifacts) {
            rv.quantized_artifacts = quantized_artifacts;
        }
        if (execution) {
            rv.execution = execution;
        }
        if (tokenizer) {
            rv.tokenizer = tokenizer;
        }
        return rv;
    }

    #! Normalizes artifact metadata after JSON or REST decoding
    /** @param artifact decoded artifact metadata

        @return typed artifact metadata

        @since QoreModelRegistry 1.0.0
    */
    static hash<ModelArtifactInfo> normalizeArtifactInfo(hash<auto> artifact) {
        *hash<ArtifactRef> artifact_ref;
        if (exists artifact.artifact_ref) {
            auto raw_artifact_ref = remove artifact.artifact_ref;
            if (raw_artifact_ref) {
                artifact_ref = cast<hash<ArtifactRef>>(raw_artifact_ref);
            }
        }
        hash<ModelArtifactInfo> rv = cast<hash<ModelArtifactInfo>>(artifact);
        if (artifact_ref) {
            rv.artifact_ref = artifact_ref;
        }
        return rv;
    }

    #! Normalizes a list of artifact metadata hashes
    /** @param artifacts decoded artifact metadata list

        @return typed artifact metadata list

        @since QoreModelRegistry 1.0.0
    */
    static list<hash<ModelArtifactInfo>> normalizeArtifactInfos(auto artifacts) {
        list<hash<ModelArtifactInfo>> result();
        foreach auto artifact in (artifacts) {
            if (artifact.typeCode() != NT_HASH) {
                throw "RUNTIME-CAST-ERROR",
                    sprintf("cannot convert artifact metadata element of type %y to hash<ModelArtifactInfo>",
                        artifact.fullType());
            }
            push result, AbstractModelRegistryBackend::normalizeArtifactInfo(artifact);
        }
        return result;
    }

    #! Lists all versions of a named model
    /** @param name the model name

        @return a list of version metadata hashes, ordered oldest to newest
    */
    abstract list<hash<ModelVersionInfo>> listVersions(string name);

    #! Lists all model names in the registry
    /** @return a sorted list of model name strings
    */
    abstract list<string> listModels();

    #! Tags a specific version of a model
    /** @param name the model name
        @param version_id the version ID to tag
        @param tag_name the tag to apply

        @throw ML-REGISTRY-ERROR if the version is not found or the tag name is invalid (see @ref validateTagName())
    */
    abstract nothing tag(string name, string version_id, string tag_name);

    #! Removes a tag from a specific version
    /** @param name the model name
        @param version_id the version ID
        @param tag_name the tag to remove

        @throw ML-REGISTRY-ERROR if the version is not found or the tag name is invalid (see @ref validateTagName())
    */
    abstract nothing untag(string name, string version_id, string tag_name);

    #! Prunes old versions of a model
    /** @param name the model name
        @param options prune options controlling retention policy

        @return the number of versions deleted
    */
    abstract int prune(string name, *hash<PruneOptions> options);

    #! Deletes a model and all its versions from the registry
    /** @param name the model name

        @throw ML-REGISTRY-ERROR if the model is not found
    */
    abstract nothing deleteModel(string name);

    #! Returns version metadata for a specific version
    /** @param name the model name
        @param version_id the version ID

        @return the metadata hash for the version

        @throw ML-REGISTRY-ERROR if the version is not found
    */
    abstract hash<ModelVersionInfo> getVersionMetadata(string name, string version_id);

    #! Returns the tenant ID for this backend, or NOTHING if single-tenant
    /** @return the tenant ID string, or NOTHING
    */
    *string getTenantId() {
        return tenant_id;
    }

    #! Lists all tenant IDs in the registry
    /** @return a sorted list of tenant ID strings

        @note This is an administrative method — it should only be called by
        a registry instance created without a tenant_id.
    */
    abstract list<string> listTenants();

    #! Deletes all model storage for a specific tenant
    /** Used for cleanup when a user/tenant is deleted.

        @param tid the tenant ID whose storage should be deleted

        @throw ML-REGISTRY-ERROR if the tenant is not found or deletion fails
    */
    abstract nothing deleteTenantStorage(string tid);

    #! Validates a model name for safety
    /** Model names must begin with an alphanumeric character, contain only
        alphanumeric characters, hyphens, underscores, and dots, and must not
        contain \c "..". Path separators, leading dots, and traversal patterns
        are rejected to prevent path traversal attacks.

        @param name the model name to validate

        @throw ML-REGISTRY-ERROR if the name is invalid
    */
    static nothing validateModelName(string name) {
        if (!name.val()) {
            throw "ML-REGISTRY-ERROR", "model name must not be empty";
        }
        if (name !~ /\A[a-zA-Z0-9][a-zA-Z0-9_.\-]*\z/ || name.find("..") >= 0) {
            throw "ML-REGISTRY-ERROR",
                sprintf("invalid model name '%s': must start with an alphanumeric character, "
                    "contain only alphanumeric characters, hyphens, underscores, and dots, "
                    "and must not contain '..'", name);
        }
    }

    #! Validates a version ID for safety
    /** Version IDs must begin with an alphanumeric character, contain only
        alphanumeric characters, hyphens, underscores, and dots, and must not
        contain \c "..". Path separators, leading dots, and traversal patterns
        are rejected to prevent path traversal attacks.

        @param version_id the version ID to validate

        @throw ML-REGISTRY-ERROR if the version ID is invalid
    */
    static nothing validateVersionId(string version_id) {
        if (!version_id.val()) {
            throw "ML-REGISTRY-ERROR", "version_id must not be empty";
        }
        if (version_id !~ /\A[a-zA-Z0-9][a-zA-Z0-9_.\-]*\z/ || version_id.find("..") >= 0) {
            throw "ML-REGISTRY-ERROR",
                sprintf("invalid version_id '%s': must start with an alphanumeric character, "
                    "contain only alphanumeric characters, hyphens, underscores, and dots, "
                    "and must not contain '..'", version_id);
        }
    }

    #! Validates a tenant ID for safety
    /** Tenant IDs must contain only alphanumeric characters, hyphens, and underscores.

        @param tid the tenant ID to validate

        @throw ML-REGISTRY-ERROR if the tenant ID is invalid
    */
    static nothing validateTenantId(string tid) {
        if (!tid.val() || tid !~ /\A[a-zA-Z0-9_-]+\z/) {
            throw "ML-REGISTRY-ERROR",
                sprintf("invalid tenant_id '%s': must contain only alphanumeric "
                    "characters, hyphens, and underscores", tid);
        }
    }

    #! Validates an artifact name as the name of a file in a package
    /** @param artifact_name the artifact name to validate

        @throw ML-REGISTRY-ERROR if the name is empty, \c ".", or \c "..", or has a path separator or a null
        character

        @since QoreModelRegistry 1.5
    */
    static nothing validateArtifactName(string artifact_name) {
        if (!artifact_name.val()) {
            throw "ML-REGISTRY-ERROR", "artifact name must not be empty";
        }
        if (artifact_name == "." || artifact_name == ".." || artifact_name =~ /[\\\/\x00]/) {
            throw "ML-REGISTRY-ERROR", sprintf("invalid artifact name '%s': path separators, null characters, and "
                "traversal segments are not allowed", artifact_name);
        }
    }

    #! Returns True if a format is valid
    /** @param format the format to check

        @return True if @ref validateFormat() accepts the format

        @since QoreModelRegistry 1.5
    */
    static bool isValidFormat(string format) {
        return format.length() <= MaxFormatLength && format =~ /\A[a-zA-Z0-9_+\-]+\z/;
    }

    #! Validates the format of a version or artifact
    /** The format is the extension of a file name. It has 1 to 50 letters, digits, hyphens, underscores, and plus
        signs, for example \c "onnx" or \c "pytorch-pickle".

        @param format the format to validate

        @throw ML-REGISTRY-ERROR if the format is invalid

        @since QoreModelRegistry 1.5
    */
    static nothing validateFormat(string format) {
        if (!AbstractModelRegistryBackend::isValidFormat(format)) {
            throw "ML-REGISTRY-ERROR", sprintf("invalid format '%s': it must have 1 to %d alphanumeric characters, "
                "hyphens, underscores, and plus signs", format, MaxFormatLength);
        }
    }

    #! Validates the format of a version and those of its artifacts
    /** @param metadata the metadata of the version

        @throw ML-REGISTRY-ERROR if a format is invalid

        @since QoreModelRegistry 1.5
    */
    static nothing validateFormats(hash<ModelVersionInfo> metadata) {
        if (exists metadata.format) {
            AbstractModelRegistryBackend::validateFormat(metadata.format);
        }
        map AbstractModelRegistryBackend::validateFormat($1.format), metadata.artifacts, exists $1.format;
    }

    #! Validates a tag name
    /** A tag can have any other character, also \c "/".

        @param tag_name the tag name to validate

        @throw ML-REGISTRY-ERROR if the name is empty, \c ".", or \c "..", which cannot be a segment of a path

        @since QoreModelRegistry 1.5
    */
    static nothing validateTagName(string tag_name) {
        if (!tag_name.val()) {
            throw "ML-REGISTRY-ERROR", "tag name must not be empty";
        }
        if (tag_name == "." || tag_name == "..") {
            throw "ML-REGISTRY-ERROR", sprintf("invalid tag name '%s': it cannot be a segment of a path", tag_name);
        }
    }
}

} # namespace QoreModelRegistry
