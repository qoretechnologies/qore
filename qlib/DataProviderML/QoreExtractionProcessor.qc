# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreExtractionProcessor class definition

/* QoreExtractionProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that extracts structured data from text using an LLM
/** Uses an LLM to extract typed structured data from a text field according
    to a schema template (NER, invoice, contact, sentiment) or a custom schema.
    Choose a preset with \c schema_template. To define customer-specific fields, omit the preset and supply
    \c custom_schema with a name, description, and list of fields. A field is required by default. For example,
    a shipment schema can declare a string reference, an ISO delivery date as a string, and an integer quantity.
    A configured preset takes precedence over a custom schema. Each output record carries the extracted fields,
    validation status and model usage. Invalid records also carry the validation errors.

    @par Example:
    @code{.py}
QoreExtractionProcessor proc({
    "text_field": "body",
    "schema_template": "ner",
    "llm_mode": "http",
    "llm_url": "http://localhost:8080",
    "llm_model": "gpt-4o",
});
    @endcode

*/
public class QoreExtractionProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreExtractionProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_TRANSFORM,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "text_field": <DataProviderOptionInfo>{
                "display_name": "Text field",
                "short_desc": "Which text field to extract from",
                "desc": "The name of the text field in each record to run extraction on.",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "schema_template": <DataProviderOptionInfo>{
                "display_name": "Schema template",
                "short_desc": "Built-in extraction schema to use",
                "desc": "A built-in schema template name. One of `schema_template` or "
                    "`custom_schema` must be provided.\n\n"
                    "Available templates:\n"
                    "- `ner` — Named Entity Recognition (entities with type, text, position, "
                    "confidence)\n"
                    "- `invoice` — Invoice data (number, date, vendor, line items, total)\n"
                    "- `contact` — Contact information (name, email, phone, company)\n"
                    "- `sentiment` — Sentiment analysis (overall sentiment, score, aspects)",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "ner",
                        "display_name": "Named entity recognition",
                        "desc": "Extract entities with type, text, character offsets, "
                            "and confidence",
                    },
                    <AllowedValueInfo>{
                        "value": "invoice",
                        "display_name": "Invoice data",
                        "desc": "Extract invoice number, date, vendor, line items, totals",
                    },
                    <AllowedValueInfo>{
                        "value": "contact",
                        "display_name": "Contact information",
                        "desc": "Extract name, email, phone, company, title, address",
                    },
                    <AllowedValueInfo>{
                        "value": "sentiment",
                        "display_name": "Sentiment analysis",
                        "desc": "Extract overall sentiment, score, per-aspect breakdown",
                    },
                ),
            },
            "custom_schema": <DataProviderOptionInfo>{
                "display_name": "Custom schema",
                "short_desc": "Custom extraction schema as a hash",
                "desc": "Omit `schema_template` and set `name`, `description`, and a nonempty list of "
                    "`fields`. Each field has a unique `name`, a `description`, and a JSON type "
                    "(`string`, `number`, `integer`, `boolean`, `array`, or `object`). "
                    "`required` defaults to true. Array fields can specify `items`, object fields "
                    "can specify `properties`, and `enum_values` lists the permitted values.",
                "type": AbstractDataProviderTypeMap."hash",
                "required": False,
            },
            "llm_mode": <DataProviderOptionInfo>{
                "display_name": "LLM mode",
                "short_desc": "How to connect to the LLM",
                "desc": "The LLM backend mode:\n"
                    "- `http` — OpenAI-compatible endpoint (SGLang, vLLM, OpenAI)\n"
                    "- `anthropic` — Anthropic Messages API",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "http",
                        "display_name": "HTTP (OpenAI-compatible)",
                        "desc": "Connect to an OpenAI-compatible chat completions endpoint",
                    },
                    <AllowedValueInfo>{
                        "value": "anthropic",
                        "display_name": "Anthropic",
                        "desc": "Connect to the Anthropic Messages API",
                    },
                ),
            },
            "llm_url": <DataProviderOptionInfo>{
                "display_name": "LLM URL",
                "short_desc": "Base URL of the LLM service",
                "desc": "Base URL of the LLM service. Required for `http` and `anthropic` "
                    "modes (e.g., `http://localhost:8080` or `https://api.anthropic.com`).",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
            },
            "llm_model": <DataProviderOptionInfo>{
                "display_name": "LLM model",
                "short_desc": "Model name for the LLM",
                "desc": "Model name to pass in the LLM request (e.g., `gpt-4o`, "
                    "`claude-sonnet-4-20250514`).",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
            },
            "llm_api_key": <DataProviderOptionInfo>{
                "display_name": "LLM API key",
                "short_desc": "API key for LLM authentication",
                "desc": "API key for authenticating with the LLM service.",
                "type": AbstractDataProviderTypeMap."string",
                "required": False,
                "sensitive": True,
            },
            "temperature": <DataProviderOptionInfo>{
                "display_name": "Temperature",
                "short_desc": "Sampling temperature for extraction",
                "desc": "LLM sampling temperature. Use 0.0 for deterministic extraction "
                    "(recommended). Higher values increase randomness.",
                "type": AbstractDataProviderTypeMap."float",
                "required": False,
                "default_value": 0.0,
            },
            "max_retries": <DataProviderOptionInfo>{
                "display_name": "Max retries",
                "short_desc": "Maximum retry attempts on validation failure",
                "desc": "Maximum number of retry attempts when extraction output fails "
                    "schema validation. Default is 2.",
                "type": AbstractDataProviderTypeMap."int",
                "required": False,
                "default_value": 2,
            },
        };
    }

    private {
        #! Configured text field name
        string text_field;

        #! The extraction pipeline
        QoreStructuredExtraction::ExtractionPipeline pipeline;

        #! Whether configured
        bool configured = False;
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

        # Build the extraction schema
        hash<QoreStructuredExtraction::ExtractionSchemaInfo> schema;
        if (copts.schema_template.val()) {
            schema = QoreStructuredExtraction::ExtractionSchema::getTemplate(
                copts.schema_template);
        } else if (copts.custom_schema) {
            schema = buildCustomSchema(copts.custom_schema);
        } else {
            throw "CONSTRUCTOR-ERROR",
                "one of schema_template or custom_schema must be provided";
        }

        # Build the LLM backend
        string llm_mode = copts.llm_mode;
        if (!llm_mode.val()) {
            throw "CONSTRUCTOR-ERROR", "llm_mode option is required";
        }

        hash<QoreLlmUtils::LlmBackendConfig> llm_config(
            {"mode": llm_mode});
        if (copts.llm_url.val()) {
            llm_config.url = copts.llm_url;
        }
        if (copts.llm_model.val()) {
            llm_config.model = copts.llm_model;
        }
        if (copts.llm_api_key.val()) {
            llm_config.api_key = copts.llm_api_key;
        }
        if (exists copts.temperature) {
            llm_config.temperature = copts.temperature.toFloat();
        }

        QoreLlmUtils::LlmBackend llm(llm_config);

        # Build the pipeline
        *hash<QoreStructuredExtraction::ExtractionPipelineOptions> pipe_opts;
        if (exists copts.max_retries) {
            pipe_opts = <QoreStructuredExtraction::ExtractionPipelineOptions>{
                "max_retries": copts.max_retries.toInt(),
            };
        }
        pipeline = new QoreStructuredExtraction::ExtractionPipeline(llm, schema, pipe_opts);

        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "extract-structured";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Extracts structured data from text using an LLM — for example, pulling names "
            "and addresses from emails, line items from invoices, or sentiment from reviews; "
            "adds extracted fields to each record";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Processes a single record: extracts structured data and enriches the record
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreExtractionProcessor: not configured; provide constructor options";
        }

        hash<auto> result = {} + record;

        string text =
            DataProvider::AbstractDataProvider::getFieldValue(record, text_field).toString();

        hash<QoreStructuredExtraction::ExtractionResult> extraction =
            pipeline.extractData(text);

        result._extracted = extraction.extracted;
        result._extraction_valid = extraction.valid;
        result._extraction_usage = extraction.usage;
        if (extraction.validation_errors) {
            result._extraction_errors = extraction.validation_errors;
        }

        return result;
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
                "QoreExtractionProcessor: not configured; provide constructor options";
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

        list<string> texts = AbstractDataProviderMLProcessor::getShapeFieldStringValues(
            records, shape, text_field, count);
        list<auto> extracted;
        list<bool> valid;
        list<auto> usage;
        list<auto> errors;
        bool has_errors = False;
        for (int row = 0; row < count; ++row) {
            hash<QoreStructuredExtraction::ExtractionResult> extraction =
                pipeline.extractData(texts[row]);
            push extracted, extraction.extracted;
            push valid, extraction.valid;
            push usage, extraction.usage;
            if (extraction.validation_errors) {
                push errors, extraction.validation_errors;
                has_errors = True;
            } else {
                push errors, NOTHING;
            }
        }

        hash<auto> new_columns = {
            "_extracted": extracted,
            "_extraction_valid": valid,
            "_extraction_usage": usage,
        };
        if (has_errors) {
            new_columns._extraction_errors = errors;
        }

        return DataProvider::AbstractDataProcessor::appendShapeColumns(records, shape, new_columns);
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
        hash<auto> bulk = DataProvider::AbstractDataProcessor::alignedRecordsToHashList(results);
        return AbstractDataProviderMLProcessor::convertBulkOutputShape(bulk, shape);
    }

    #! Supports shaped bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_TRANSFORM;
    }

    #! Returns NOTHING — output type is dynamic (input record enriched with extraction fields)
    private *DataProvider::AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return NOTHING;
    }

    #! Builds a custom ExtractionSchemaInfo from a user-provided hash
    private hash<QoreStructuredExtraction::ExtractionSchemaInfo> buildCustomSchema(
            hash<auto> schema_hash) {
        if (schema_hash.name.typeCode() != NT_STRING || !schema_hash.name.val()) {
            throw "CONSTRUCTOR-ERROR", "custom_schema must have a 'name' key";
        }
        if (schema_hash.description.typeCode() != NT_STRING || !schema_hash.description.val()) {
            throw "CONSTRUCTOR-ERROR", "custom_schema must have a 'description' key";
        }
        if (!schema_hash.fields || schema_hash.fields.typeCode() != NT_LIST) {
            throw "CONSTRUCTOR-ERROR",
                "custom_schema must have a 'fields' key with a list of field definitions";
        }

        list<hash<QoreStructuredExtraction::ExtractionFieldDef>> fields = ();
        hash<string, bool> names;
        foreach auto field in (schema_hash.fields) {
            if (field.typeCode() != NT_HASH || field.name.typeCode() != NT_STRING || !field.name.val()
                    || field.description.typeCode() != NT_STRING || !field.description.val()) {
                throw "CONSTRUCTOR-ERROR", "each field in custom_schema.fields needs a name and description";
            }
            if (!inlist(field.type, ("string", "number", "integer", "boolean", "array", "object"))) {
                throw "CONSTRUCTOR-ERROR", sprintf("unsupported type %y for extraction field %y",
                    field.type, field.name);
            }
            if (names{field.name}) {
                throw "CONSTRUCTOR-ERROR", sprintf("duplicate extraction field %y", field.name);
            }
            names{field.name} = True;
            push fields, <QoreStructuredExtraction::ExtractionFieldDef>{
                "name": field.name,
                "type": field.type,
                "description": field.description,
                "required": field.required ?? True,
                "items": field.items,
                "properties": field.properties,
                "enum_values": field.enum_values,
            };
        }

        return <QoreStructuredExtraction::ExtractionSchemaInfo>{
            "name": schema_hash.name,
            "description": schema_hash.description,
            "fields": fields,
        };
    }
}
}
