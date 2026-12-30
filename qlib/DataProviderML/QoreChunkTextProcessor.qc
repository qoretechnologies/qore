# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreChunkTextProcessor class definition

/** QoreChunkTextProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProviderML module
public namespace DataProviderML {
#! Pipeline processor that splits text records into token-bounded chunks
/** For each input record, splits the specified text field into overlapping
    token-bounded chunks using @ref QoreTokenizerUtils::DocumentChunker "DocumentChunker".
    Each chunk becomes a separate output record containing the original record fields
    plus chunk metadata.

    This is a @ref DataProvider::DPC_AGGREGATE processor because it produces multiple output records
    per input record (one per chunk).

    @par Example:
    @code{.py}
QoreChunkTextProcessor proc({
    "text_field": "body",
    "chunk_size": 512,
    "chunk_overlap": 64,
    "tokenizer_config_path": "/path/to/tokenizer.json",
});
    @endcode

*/
public class QoreChunkTextProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreChunkTextProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "text_field": <DataProviderOptionInfo>{
                "display_name": "Text field",
                "short_desc": "Which text field to chunk",
                "desc": "The name of the text field in each record to split into chunks. "
                    "Each output record will contain the original record fields plus "
                    "`chunk_text`, `chunk_index`, and `chunk_token_count`.",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "chunk_size": <DataProviderOptionInfo>{
                "display_name": "Chunk size",
                "short_desc": "Maximum tokens per chunk",
                "desc": "The maximum number of tokens in each output chunk. Smaller chunks "
                    "improve search precision (finding the exact relevant passage), while larger "
                    "chunks preserve more surrounding context.",
                "type": AbstractDataProviderTypeMap."int",
                "default_value": 512,
                "allowed_values_creatable": True,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": 256,
                        "display_name": "Small (256)",
                        "desc": "Best for short-answer retrieval and small embedding models — "
                            "high precision, less context per chunk",
                    },
                    <AllowedValueInfo>{
                        "value": 512,
                        "display_name": "Standard (512)",
                        "desc": "Good balance of precision and context — works well with most "
                            "embedding models including bge-m3 and OpenAI",
                    },
                    <AllowedValueInfo>{
                        "value": 1024,
                        "display_name": "Large (1024)",
                        "desc": "Preserves more surrounding context per chunk — useful for "
                            "documents where paragraphs are long and context matters",
                    },
                ),
            },
            "chunk_overlap": <DataProviderOptionInfo>{
                "display_name": "Chunk overlap",
                "short_desc": "Shared tokens between consecutive chunks",
                "desc": "The number of tokens shared between consecutive chunks to prevent "
                    "information loss at chunk boundaries. A sentence that spans a boundary "
                    "will appear in both chunks.",
                "type": AbstractDataProviderTypeMap."int",
                "default_value": 64,
                "allowed_values_creatable": True,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": 0,
                        "display_name": "None (0)",
                        "desc": "No overlap — each chunk is independent; fastest but may miss "
                            "information at boundaries",
                    },
                    <AllowedValueInfo>{
                        "value": 32,
                        "display_name": "Small (32)",
                        "desc": "Minimal overlap for sentence continuity at boundaries",
                    },
                    <AllowedValueInfo>{
                        "value": 64,
                        "display_name": "Standard (64)",
                        "desc": "Good default — about 12%% of a 512-token chunk, enough to "
                            "capture most boundary sentences",
                    },
                    <AllowedValueInfo>{
                        "value": 128,
                        "display_name": "Large (128)",
                        "desc": "Generous overlap for maximum context preservation at the cost "
                            "of more chunks and storage",
                    },
                ),
            },
            "tokenizer_config_path": <DataProviderOptionInfo>{
                "display_name": "Tokenizer config location",
                "short_desc": "Location of a HuggingFace tokenizer.json file",
                "desc": "The location of a HuggingFace `tokenizer.json` configuration "
                    "file, read with `FileLocationHandler::getTextFileFromLocation()` (a "
                    "bare path or any registered scheme: `file://`, `http(s)://`, `sftp://`, "
                    "...). This file defines the vocabulary and tokenization rules used to "
                    "measure chunk boundaries accurately for a specific model. Provide either "
                    "this option or `tokenizer_model_name` to load the tokenizer from "
                    "QoreModelRegistry.",
                "type": AbstractDataProviderType::get(StringOrNothingType, NOTHING, {
                    DTT_FromLocation: True,
                }),
            },
            "tokenizer_model_name": <DataProviderOptionInfo>{
                "display_name": "Tokenizer model name",
                "short_desc": "Registry model containing tokenizer.json",
                "desc": "The QoreModelRegistry model/package name that contains a "
                    "`tokenizer.json` artifact.",
                "type": AbstractDataProviderTypeMap."string",
            },
            "tokenizer_model_version": <DataProviderOptionInfo>{
                "display_name": "Tokenizer model version",
                "short_desc": "Registry model version or latest",
                "desc": "Optional model version ID. Omit or use `latest` to load the most "
                    "recent registered tokenizer package.",
                "type": AbstractDataProviderTypeMap."string",
            },
            "tokenizer_artifact_name": <DataProviderOptionInfo>{
                "display_name": "Tokenizer artifact name",
                "short_desc": "Named tokenizer artifact in the registry package",
                "desc": "Optional named artifact to load. Defaults to the package manifest's "
                    "`tokenizer.json` artifact.",
                "type": AbstractDataProviderTypeMap."string",
            },
        } + AbstractDataProviderMLProcessor::ModelRegistryConstructorOptions;
    }

    private {
        #! Configured text field name
        string text_field;

        #! Maximum tokens per chunk
        int chunk_size;

        #! Overlapping tokens between chunks
        int chunk_overlap;

        #! Path to the tokenizer config
        *string tokenizer_config_path;

        #! Registry model/package containing tokenizer.json
        *string tokenizer_model_name;

        #! Registry model version
        *string tokenizer_model_version;

        #! Registry tokenizer artifact name
        *string tokenizer_artifact_name;

        #! Registry backend options
        hash<auto> registry_options;

        #! Lazy-initialized DocumentChunker
        *QoreTokenizerUtils::DocumentChunker chunker;

        #! Whether configured
        bool configured = False;
    }

    private:internal {
        #! The URL parse mode of the code that created or deserialized the processor
        /** The locations of the options, read when the first record is processed, are read in at least this
            mode; it is not serialized, and a derived class cannot set it
        */
        transient UrlParseMode creator_url_mode = get_url_parse_mode();
    }

    private:internal {
        #! the permission to replace the references in the location of the tokenizer, if there is one
        transient *EnvReferenceProof env_proof;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        checkFieldPathOptions(options, copts);
        text_field = copts.text_field;
        if (!text_field.val()) {
            throw "CONSTRUCTOR-ERROR", "text_field option is required";
        }
        # the code that creates the object may hand on the permission to replace the references in the location
        env_proof = EnvReferenceProof::takeGranted(copts.tokenizer_config_path);
        # a reference to an environment variable is refused for the code that creates the object
        if (copts.tokenizer_config_path.val() && !env_proof) {
            FileLocationHandler::checkEnvironmentReferences(copts.tokenizer_config_path);
        }
        tokenizer_config_path = copts.tokenizer_config_path;
        tokenizer_model_name = copts.tokenizer_model_name;
        tokenizer_model_version = copts.tokenizer_model_version;
        tokenizer_artifact_name = copts.tokenizer_artifact_name;
        if (!tokenizer_config_path.val() && !tokenizer_model_name.val()) {
            throw "CONSTRUCTOR-ERROR",
                "tokenizer_config_path or tokenizer_model_name option is required";
        }
        registry_options = AbstractDataProviderMLProcessor::buildModelRegistryOptions(copts);
        chunk_size = copts.chunk_size ?? 512;
        if (chunk_size <= 0) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("chunk_size must be > 0; got %d", chunk_size);
        }
        chunk_overlap = copts.chunk_overlap ?? 64;
        if (chunk_overlap < 0) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("chunk_overlap must be >= 0; got %d", chunk_overlap);
        }
        if (chunk_overlap >= chunk_size) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("chunk_overlap (%d) must be less than chunk_size (%d)",
                    chunk_overlap, chunk_size);
        }
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "chunk-text";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Breaks long documents into overlapping pieces sized for AI search — each "
            "input record produces one or more output records with chunk text, position, "
            "and token count, ready for embedding and vector store insertion";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Processes a single record: chunks the text field and emits multiple output records
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreChunkTextProcessor: not configured; provide constructor options";
        }

        ensureChunker();

        string text =
            DataProvider::AbstractDataProvider::getFieldValue(record, text_field).toString();

        list<hash<auto>> chunks = chunker.chunkText(text);

        # emit one output record per chunk
        list<auto> results = ();
        foreach hash<auto> chunk in (chunks) {
            hash<auto> result = {} + record;
            result.chunk_text = chunk.text;
            result.chunk_index = chunk.chunk_index;
            result.chunk_token_count = chunk.token_count;
            push results, result;
        }
        return results;
    }

    #! Flushes remaining buffered data — no buffering, so returns NOTHING
    private *list<auto> flushRecordsImpl() {
        return NOTHING;
    }

    #! Processes records in bulk hash-of-lists format without row materialization when possible
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        updatePendingOutputShape(DataProvider::DataProviderShape::HashOfLists);
        *auto result = processRecordsShapeImpl(records, DataProvider::DataProviderShape::HashOfLists);
        return exists result ? cast<hash>(result) : NOTHING;
    }

    #! Processes an explicitly negotiated pipeline shape without row materialization when possible
    private *auto processRecordsShapeImpl(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreChunkTextProcessor: not configured; provide constructor options";
        }

        updatePendingOutputShape(shape);
        if (shape == DataProvider::DataProviderShape::RowRecords) {
            return processRecordImpl(records);
        }

        if (!DataProvider::AbstractDataProvider::isPlainFieldPath(text_field)) {
            return processShapeRowsFallback(records, shape);
        }

        int count = DataProvider::AbstractDataProcessor::shapeRecordCount(records, shape);
        if (!count) {
            return;
        }

        ensureChunker();
        list<string> texts = AbstractDataProviderMLProcessor::getShapeFieldStringValues(
            records, shape, text_field, count);
        list<int> source_indices;
        list<string> chunk_texts;
        list<int> chunk_indices;
        list<int> chunk_token_counts;

        for (int row = 0; row < count; ++row) {
            list<hash<auto>> chunks = chunker.chunkText(texts[row]);
            foreach hash<auto> chunk in (chunks) {
                push source_indices, row;
                push chunk_texts, chunk.text;
                push chunk_indices, chunk.chunk_index;
                push chunk_token_counts, chunk.token_count;
            }
        }

        return AbstractDataProviderMLProcessor::appendGeneratedShapeRows(records, shape, source_indices, {
            "chunk_text": chunk_texts,
            "chunk_index": chunk_indices,
            "chunk_token_count": chunk_token_counts,
        });
    }

    #! Uses the row-oriented implementation when a column fast path is not safe
    private *auto processShapeRowsFallback(auto records, DataProvider::DataProviderShape shape) {
        list<auto> rows = DataProvider::AbstractDataProcessor::convertShape(
            records, shape, DataProvider::DataProviderShape::RowRecords);
        *list<auto> results;
        foreach auto row in (rows) {
            *auto row_result = processRecordImpl(row);
            if (exists row_result) {
                if (row_result.typeCode() == NT_LIST) {
                    results += row_result;
                } else {
                    push results, row_result;
                }
            }
        }
        if (!results) {
            return;
        }
        hash<auto> bulk = DataProvider::AbstractDataProcessor::recordsToHashList(results);
        return AbstractDataProviderMLProcessor::convertBulkOutputShape(bulk, shape);
    }

    #! Ensures that the object is initialized, reading its locations in at least the URL parse mode of its creator
    private ensureChunker() {
        if (!chunker) {
            *string config_text = readPermittedConfig();
            call_with_url_parse_mode_floor(creator_url_mode, sub () {
                ensureChunkerIntern(config_text);
            });
        }
    }

    #! Returns the tokenizer configuration, if the host permitted the references in its location
    /** The permission is used here, and not by a closure of the call that initializes the object: the closure would be
        one of the code that uses the object
    */
    private:internal *string readPermittedConfig() {
        if (!env_proof || tokenizer_model_name.val()) {
            return;
        }
        return env_proof.readWith(tokenizer_config_path, string sub (string location) {
            return call_with_url_parse_mode_floor(creator_url_mode, string sub () {
                return FileLocationHandler::getTextFileFromLocation(location);
            });
        });
    }

    #! Ensures the DocumentChunker is initialized (lazy creation to avoid file I/O in constructor)
    private:internal ensureChunkerIntern(*string config_text) {
        if (!chunker) {
            hash<auto> tokenizer_config;
            *hash<auto> tokenizer_runtime_config;
            if (tokenizer_model_name.val()) {
                QoreModelRegistry::ModelRegistry registry(registry_options);
                hash<auto> tokenizer_package = registry.loadTokenizerPackageConfig(
                    tokenizer_model_name, tokenizer_model_version, tokenizer_artifact_name);
                tokenizer_config = tokenizer_package.tokenizer_json;
                tokenizer_runtime_config = tokenizer_package.tokenizer_config;
            } else {
                tokenizer_config = parse_json(config_text
                        ?? FileLocationHandler::getTextFileFromLocation(tokenizer_config_path));
            }
            chunker = new QoreTokenizerUtils::DocumentChunker(tokenizer_config, {
                "chunk_size": chunk_size,
                "chunk_overlap": chunk_overlap,
                "tokenizer_runtime_config": tokenizer_runtime_config,
            });
        }
    }

    #! Supports shaped bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_AGGREGATE;
    }

    #! Returns NOTHING — output type is dynamic (input record enriched with chunk fields)
    private *DataProvider::AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return NOTHING;
    }
}
}
