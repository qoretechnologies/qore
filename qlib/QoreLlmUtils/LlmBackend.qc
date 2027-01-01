# -*- mode: qore; indent-tabs-mode: nil -*-

/*  LlmBackend.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see LlmBackend
public namespace QoreLlmUtils {

#! Result from generic structured-output repair
public hashdecl LlmStructuredRepairResult {
    #! True when the value could be parsed or coerced as requested
    bool valid;
    #! True when the returned value differs from the supplied value
    bool repaired = False;
    #! Parsed or coerced value
    *auto value;
    #! Stable machine-readable error code
    *string error_code;
    #! Human-readable error detail
    *string error_detail;
    #! Stable machine-readable repair type
    *string repair_kind;
    #! Stable fingerprint for retry / rejection grouping
    *string failure_fingerprint;
}

#! Per-call options of the OpenAI-compatible chat-completions facade, given beside the request body
/** These options hold values that cannot travel in an OpenAI-shaped (JSON) request body, so a caller that forwards
    such a body unchanged, such as an LLM gateway, can still control the call.

    @see LlmBackend::chatCompletions(), LlmBackend::chatCompletionsStream()
*/
public hashdecl LlmFacadeCallOptions {
    #! Cancellation token of the call
    /** Calling @ref LlmCancellation::cancel() from any thread stops the call: a request not yet sent is not sent,
        a request in flight has its connection closed (also while its response or its next stream event is
        awaited), no retry or repair request follows, and the call raises \c LLM-CANCELLED.
    */
    *LlmCancellation cancellation;

    #! Optional per-call telemetry observer (overrides @ref LlmBackendConfig::telemetry_observer)
    /** @since QoreLlmUtils 1.8
    */
    *hash<LlmTelemetryObserver> telemetry_observer;

    #! Optional per-call telemetry context (overrides @ref LlmBackendConfig::telemetry_context)
    /** @since QoreLlmUtils 1.8
    */
    *hash<auto> telemetry_context;

    #! Optional attempt correlation ID shared across multi-backend failover calls (qore#9838)
    /** @since QoreLlmUtils 1.8
    */
    *string attempt_correlation_id;

    #! Optional initial attempt cause override (e.g. @ref LlmAttemptCause::Fallback for a backup backend)
    /** @since QoreLlmUtils 1.8
    */
    *enum<LlmAttemptCause> attempt_cause;

    #! Optional sanitized reason token for @ref attempt_cause (never peer error text)
    /** @since QoreLlmUtils 1.8
    */
    *string attempt_cause_reason;
}

#! Provider-neutral helpers for parsing and repairing structured LLM output
/** LLM providers differ in how strictly they enforce JSON schema and tool
    argument shapes.  This class centralizes conservative, provider-neutral
    repairs that are safe before a caller applies domain-specific validation:
    fenced JSON extraction, hidden-reasoning tag removal, balanced JSON prefix
    parsing, and schema-guided object/array coercion for nested values that
    were returned as JSON strings.
*/
public class LlmStructuredRepair {
    #! Parses any JSON value, optionally checking the expected JSON type
    static hash<LlmStructuredRepairResult> parseJsonValue(auto raw,
            *string expected_type) {
        if (!exists raw) {
            return makeInvalid("missing-value", "no value was supplied");
        }

        if (raw.typeCode() != NT_STRING) {
            if (expected_type.val()
                    && !valueMatchesJsonType(raw, expected_type)) {
                return makeInvalid("json-type-mismatch",
                    sprintf("expected JSON %s but received %s",
                        expected_type, raw.type()));
            }
            return makeValid(raw, False, NOTHING);
        }

        string original = raw;
        string cleaned = cleanJsonText(original);
        if (!cleaned.val()) {
            return makeInvalid("empty-json-text",
                "the model returned no JSON text");
        }

        try {
            auto parsed = parse_json(cleaned, json_peer_parse_options());
            return validateParsed(parsed, expected_type,
                cleaned != trim(original), "json-text-cleaned");
        } catch (hash<ExceptionInfo> ex) {
            *string json_literal_repair =
                normalizePythonStyleJsonLiterals(cleaned);
            if (json_literal_repair.val()
                    && json_literal_repair != cleaned) {
                try {
                    auto parsed = parse_json(json_literal_repair, json_peer_parse_options());
                    return validateParsed(parsed, expected_type, True,
                        "json-python-literals");
                } catch (hash<ExceptionInfo> ex_lit) {
                    if (!startsWithJsonContainer(json_literal_repair)) {
                        hash<LlmStructuredRepairResult> embedded =
                            parseEmbeddedBalancedJsonSpan(
                                json_literal_repair, expected_type,
                                "json-python-literals-embedded");
                        if (embedded.valid) {
                            return embedded;
                        }
                    }
                    # Keep the original parse path below so balanced-prefix /
                    # balanced-completion repair still gets a chance.  The
                    # Python-literal error is included if all repair paths fail.
                    ex.desc = sprintf("%s; Python-style literal repair "
                        "also failed: %s", ex.desc, ex_lit.desc);
                }
            }
            *string prefix = extractBalancedJsonPrefix(cleaned);
            if (prefix.val() && prefix != cleaned) {
                try {
                    auto parsed = parse_json(prefix, json_peer_parse_options());
                    return validateParsed(parsed, expected_type, True,
                        "json-balanced-prefix");
                } catch (hash<ExceptionInfo> ex2) {
                    *string completed = completeBalancedJsonText(cleaned);
                    if (completed.val() && completed != cleaned) {
                        try {
                            auto parsed = parse_json(completed, json_peer_parse_options());
                            return validateParsed(parsed, expected_type, True,
                                "json-balanced-completion");
                        } catch (hash<ExceptionInfo> ex3) {
                            return makeInvalid("invalid-json",
                                sprintf("%s; balanced prefix also failed: "
                                    "%s; balanced completion also failed: %s",
                                    ex.desc, ex2.desc, ex3.desc));
                        }
                    }
                    return makeInvalid("invalid-json",
                        sprintf("%s; balanced prefix also failed: %s",
                            ex.desc, ex2.desc));
                }
            }
            if (!startsWithJsonContainer(cleaned)) {
                # A fence followed by prose is intentionally retained by the
                # general text cleaner. Preserve the structured parser's
                # established repair identity for that JSON-prefix case.
                hash<LlmStructuredRepairResult> embedded =
                    parseEmbeddedBalancedJsonSpan(cleaned, expected_type,
                        cleaned.startsWith("```") ? "json-balanced-prefix"
                            : "json-balanced-embedded");
                if (embedded.valid) {
                    return embedded;
                }
            }
            *string completed = completeBalancedJsonText(cleaned);
            if (completed.val() && completed != cleaned) {
                try {
                    auto parsed = parse_json(completed, json_peer_parse_options());
                    return validateParsed(parsed, expected_type, True,
                        "json-balanced-completion");
                } catch (hash<ExceptionInfo> ex2) {
                    return makeInvalid("invalid-json",
                        sprintf("%s; balanced completion also failed: %s",
                            ex.desc, ex2.desc));
                }
            }
            return makeInvalid("invalid-json", ex.desc);
        }
    }

    #! Parses a JSON object from a hash or JSON string
    static hash<LlmStructuredRepairResult> parseJsonObject(auto raw) {
        return parseJsonValue(raw, "object");
    }

    #! Parses a JSON array from a list or JSON string
    static hash<LlmStructuredRepairResult> parseJsonArray(auto raw) {
        return parseJsonValue(raw, "array");
    }

    #! Coerces nested object / array values according to a JSON schema
    /** Only safe structural coercions are performed.  A string value is
        parsed as JSON when the matching schema position expects an object
        or array.  Other scalar coercions are intentionally left to the
        domain validator because they can change semantics.
    */
    static hash<LlmStructuredRepairResult> coerceBySchema(auto value,
            *hash<auto> schema) {
        if (!schema) {
            return makeValid(value, False, NOTHING);
        }
        return coerceBySchemaIntern(value, schema, "$");
    }

    private static hash<LlmStructuredRepairResult> makeValid(auto value,
            bool repaired, *string repair_kind) {
        hash<LlmStructuredRepairResult> rv = <LlmStructuredRepairResult>{
            "valid": True,
            "repaired": repaired,
            "value": value,
        };
        if (repair_kind.val()) {
            rv.repair_kind = repair_kind;
        }
        return rv;
    }

    private static *string normalizePythonStyleJsonLiterals(string text) {
        string out;
        bool changed = False;
        bool in_string = False;
        bool escaped = False;
        int len = text.length();
        int segment_start = 0;
        for (int i = 0; i < len; ++i) {
            string c = text[i];
            if (in_string) {
                if (escaped) {
                    escaped = False;
                } else if (c == "\\") {
                    escaped = True;
                } else if (c == "\"") {
                    in_string = False;
                }
                continue;
            }
            if (c == "\"") {
                in_string = True;
                continue;
            }

            *string replacement;
            int consumed = 0;
            if (i + 4 <= len && text.substr(i, 4) == "True"
                    && isJsonLiteralBoundary(text, i, 4)) {
                replacement = "true";
                consumed = 4;
            } else if (i + 5 <= len && text.substr(i, 5) == "False"
                    && isJsonLiteralBoundary(text, i, 5)) {
                replacement = "false";
                consumed = 5;
            } else if (i + 4 <= len && text.substr(i, 4) == "None"
                    && isJsonLiteralBoundary(text, i, 4)) {
                replacement = "null";
                consumed = 4;
            }

            if (replacement.val()) {
                if (i > segment_start) {
                    out += text.substr(segment_start, i - segment_start);
                }
                out += replacement;
                i += consumed - 1;
                segment_start = i + 1;
                changed = True;
            }
        }
        if (!changed) {
            return NOTHING;
        }
        if (segment_start < len) {
            out += text.substr(segment_start);
        }
        return out;
    }

    private static bool isJsonLiteralBoundary(string text, int offset,
            int literal_len) {
        if (offset > 0 && isJsonIdentifierChar(text[offset - 1])) {
            return False;
        }
        int next = offset + literal_len;
        return next >= text.length() || !isJsonIdentifierChar(text[next]);
    }

    private static bool isJsonIdentifierChar(string c) {
        return (c >= "A" && c <= "Z") || (c >= "a" && c <= "z")
            || (c >= "0" && c <= "9") || c == "_";
    }

    private static hash<LlmStructuredRepairResult> makeInvalid(string code,
            string detail) {
        string normalized = regex_subst(trim(detail), "\\s+", " ",
            RE_Global);
        if (normalized.length() > 180) {
            normalized = normalized.substr(0, 180);
        }
        return <LlmStructuredRepairResult>{
            "valid": False,
            "error_code": code,
            "error_detail": detail,
            "failure_fingerprint": code + ":" + normalized,
        };
    }

    private static string cleanJsonText(string text) {
        return trim(LlmBackend::cleanResponseText(text));
    }

    private static hash<LlmStructuredRepairResult> validateParsed(auto parsed,
            *string expected_type, bool repaired, *string repair_kind) {
        if (expected_type.val()
                && !valueMatchesJsonType(parsed, expected_type)) {
            return makeInvalid("json-type-mismatch",
                sprintf("expected JSON %s but received %s",
                    expected_type, parsed.type()));
        }
        return makeValid(parsed, repaired, repaired ? repair_kind
            : NOTHING);
    }

    private static bool valueMatchesJsonType(auto value, string json_type) {
        switch (json_type) {
            case "object":
                return value.typeCode() == NT_HASH;
            case "array":
                return value.typeCode() == NT_LIST;
            case "string":
                return value.typeCode() == NT_STRING;
            case "boolean":
                return value.typeCode() == NT_BOOLEAN;
            case "integer":
                return value.typeCode() == NT_INT;
            case "number":
                return value.typeCode() == NT_INT
                    || value.typeCode() == NT_FLOAT
                    || value.typeCode() == NT_NUMBER;
            case "null":
                return value.typeCode() == NT_NOTHING;
            default:
                return True;
        }
    }

    private static *string extractBalancedJsonPrefix(string text) {
        string trimmed = trim(text);
        if (!trimmed.val() || (trimmed[0] != "{" && trimmed[0] != "[")) {
            return NOTHING;
        }

        list<string> stack = ();
        bool in_string = False;
        bool escaped = False;
        for (int i = 0; i < trimmed.length(); ++i) {
            string c = trimmed[i];
            if (in_string) {
                if (escaped) {
                    escaped = False;
                } else if (c == "\\") {
                    escaped = True;
                } else if (c == "\"") {
                    in_string = False;
                }
                continue;
            }
            if (c == "\"") {
                in_string = True;
            } else if (c == "{" || c == "[") {
                push stack, c;
            } else if (c == "}" || c == "]") {
                if (!stack) {
                    return NOTHING;
                }
                string opener = pop stack;
                if ((opener == "{" && c != "}")
                        || (opener == "[" && c != "]")) {
                    return NOTHING;
                }
                if (!stack) {
                    string prefix = trimmed.substr(0, i + 1);
                    string suffix = trim(trimmed.substr(i + 1));
                    return suffix.val() ? prefix : trimmed;
                }
            }
        }
        return NOTHING;
    }

    #! Returns the number of nesting levels of the objects and arrays in a balanced JSON text
    private static int getNestingLevels(string text) {
        int rv = 0;
        int level = 0;
        bool in_string = False;
        for (int i = 0; i < text.length(); ++i) {
            string c = text[i];
            if (in_string) {
                if (c == "\\") {
                    # the next character is part of the string
                    ++i;
                } else if (c == "\"") {
                    in_string = False;
                }
                continue;
            }
            switch (c) {
                case "\"":
                    in_string = True;
                    break;
                case "{":
                case "[":
                    rv = max(rv, ++level);
                    break;
                case "}":
                case "]":
                    --level;
                    break;
            }
        }
        return rv;
    }

    private static bool startsWithJsonContainer(string text) {
        string trimmed = trim(text);
        return trimmed.val() && (trimmed[0] == "{" || trimmed[0] == "[");
    }

    private static hash<LlmStructuredRepairResult> parseEmbeddedBalancedJsonSpan(
            string text, *string expected_type, string repair_kind) {
        string trimmed = trim(text);
        for (int i = 0; i < trimmed.length(); ++i) {
            string c = trimmed[i];
            if (c != "{" && c != "[") {
                continue;
            }
            *string span = extractBalancedJsonPrefix(trimmed.substr(i));
            if (!span.val()) {
                continue;
            }
            try {
                auto parsed = parse_json(span, json_peer_parse_options());
                hash<LlmStructuredRepairResult> rv =
                    validateParsed(parsed, expected_type, True,
                        repair_kind);
                if (rv.valid) {
                    return rv;
                }
            } catch (hash<ExceptionInfo> ex) {
                # a part of a JSON text with too many nesting levels is not
                # the answer of the model
                int limit = json_peer_parse_options().max_depth;
                if (getNestingLevels(span) > limit) {
                    return makeInvalid("invalid-json",
                        sprintf("a JSON text has more than %d nesting levels",
                            limit));
                }
                # Keep scanning: prose can contain non-JSON brace pairs
                # before the actual structured payload.
            }
        }
        return makeInvalid("json-embedded-not-found",
            "no balanced JSON object or array was found in the text");
    }

    private static *string completeBalancedJsonText(string text) {
        string trimmed = trim(text);
        if (!trimmed.val() || (trimmed[0] != "{" && trimmed[0] != "[")) {
            return NOTHING;
        }

        list<string> stack = ();
        bool in_string = False;
        bool escaped = False;
        for (int i = 0; i < trimmed.length(); ++i) {
            string c = trimmed[i];
            if (in_string) {
                if (escaped) {
                    escaped = False;
                } else if (c == "\\") {
                    escaped = True;
                } else if (c == "\"") {
                    in_string = False;
                }
                continue;
            }
            if (c == "\"") {
                in_string = True;
            } else if (c == "{" || c == "[") {
                push stack, c;
            } else if (c == "}" || c == "]") {
                if (!stack) {
                    return NOTHING;
                }
                string opener = pop stack;
                if ((opener == "{" && c != "}")
                        || (opener == "[" && c != "]")) {
                    return NOTHING;
                }
            }
        }
        if (in_string || escaped || !stack) {
            return NOTHING;
        }

        string suffix;
        while (stack) {
            string opener = pop stack;
            suffix += opener == "{" ? "}" : "]";
        }
        return trimmed + suffix;
    }

    private static hash<LlmStructuredRepairResult> coerceBySchemaIntern(auto value,
            hash<auto> schema, string path) {
        *string schema_type = getSchemaType(schema);
        if (schema_type == "object") {
            bool repaired = False;
            auto object_value = value;
            if (object_value.typeCode() == NT_STRING) {
                hash<LlmStructuredRepairResult> parsed =
                    parseJsonObject(object_value);
                if (!parsed.valid) {
                    return makeInvalid(parsed.error_code,
                        sprintf("%s at %s", parsed.error_detail, path));
                }
                object_value = parsed.value;
                repaired = True;
            }
            if (object_value.typeCode() != NT_HASH) {
                return makeInvalid("schema-type-mismatch",
                    sprintf("expected object at %s but received %s",
                        path, object_value.type()));
            }

            hash<auto!> out;
            out += cast<hash>(object_value);
            if (schema.properties.typeCode() == NT_HASH) {
                hash<auto> properties = cast<hash>(schema.properties);
                foreach auto p in (properties.pairIterator()) {
                    if (!exists out{p.key}
                            || p.value.typeCode() != NT_HASH) {
                        continue;
                    }
                    hash<LlmStructuredRepairResult> child =
                        coerceBySchemaIntern(out{p.key},
                            cast<hash>(p.value), path + "." + p.key);
                    if (!child.valid) {
                        return child;
                    }
                    if (child.repaired) {
                        out{p.key} = child.value;
                        repaired = True;
                    }
                }
            }
            return makeValid(out, repaired, repaired
                ? "schema-json-string" : NOTHING);
        }

        if (schema_type == "array") {
            bool repaired = False;
            auto array_value = value;
            if (array_value.typeCode() == NT_STRING) {
                hash<LlmStructuredRepairResult> parsed =
                    parseJsonArray(array_value);
                if (!parsed.valid) {
                    return makeInvalid(parsed.error_code,
                        sprintf("%s at %s", parsed.error_detail, path));
                }
                array_value = parsed.value;
                repaired = True;
            }
            if (array_value.typeCode() != NT_LIST) {
                return makeInvalid("schema-type-mismatch",
                    sprintf("expected array at %s but received %s",
                        path, array_value.type()));
            }

            list<auto> out = cast<list>(array_value);
            if (schema.items.typeCode() == NT_HASH) {
                hash<auto> item_schema = cast<hash>(schema.items);
                for (int i = 0; i < out.size(); ++i) {
                    hash<LlmStructuredRepairResult> child =
                        coerceBySchemaIntern(out[i], item_schema,
                            sprintf("%s[%d]", path, i));
                    if (!child.valid) {
                        return child;
                    }
                    if (child.repaired) {
                        out[i] = child.value;
                        repaired = True;
                    }
                }
            }
            return makeValid(out, repaired, repaired
                ? "schema-json-string" : NOTHING);
        }

        return makeValid(value, False, NOTHING);
    }

    private static *string getSchemaType(hash<auto> schema) {
        if (schema.type.typeCode() == NT_STRING) {
            return schema.type;
        }
        if (schema.type.typeCode() == NT_LIST) {
            foreach auto t in (schema.type) {
                if (t.typeCode() == NT_STRING && t != "null") {
                    return t;
                }
            }
        }
        if (schema.properties.typeCode() == NT_HASH) {
            return "object";
        }
        if (schema.items.typeCode() == NT_HASH) {
            return "array";
        }
        return NOTHING;
    }
}

#! Pluggable LLM backend facade for chat completions
/** Provides a provider-neutral interface for making LLM chat completion
    calls across multiple providers.  The constructor looks up the provider
    factory in @ref LlmProviderRegistry by @ref LlmBackendConfig::mode and
    delegates all per-mode behavior to the resulting
    @ref AbstractLlmProvider instance.

    The \c callback mode is registered by this module.  Every other mode is
    provided by a separate client module, which the registry loads on demand
    the first time the mode is requested (see
    @ref LlmProviderRegistry::ProviderModuleMap), so the module does not need
    to be loaded explicitly.

    |!Mode|!Service|!Provided by|!Notes
    |\c callback|a caller-supplied OpenAI-compatible dispatcher, for example \
        an application gateway or tenant proxy|%QoreLlmUtils \
        (@ref CallbackLlmProvider)|requires \c api_callback
    |\c http|any OpenAI-compatible \c /v1/chat/completions endpoint, for \
        example OpenAI, vLLM, or an API gateway|\
        @ref openairestclientintro "OpenAiRestClient"|\
        requires \c url
    |\c sglang|SGLang's OpenAI-compatible endpoint|\
        @ref sglangrestclientintro "SGLangRestClient"|\
        requires \c url
    |\c anthropic|the Anthropic Messages API (\c /v1/messages)|\
        @ref anthropicrestclientintro "AnthropicRestClient"|\
        requires \c url
    |\c gemini|the Google Gemini \c generateContent API|\
        @ref geminirestclientintro "GeminiRestClient"|\
        requires \c api_key
    |\c vertex-ai|Gemini models on Google Vertex AI|\
        @ref vertexairestclientintro "VertexAiRestClient"|\
        requires \c provider_options.gcp_project_id
    |\c azure-openai|Azure OpenAI deployments|\
        @ref azureopenairestclientintro "AzureOpenAiRestClient"|\
        requires \c url (the resource endpoint); authenticates with an API \
        key or Microsoft Entra ID
    |\c bedrock|the AWS Bedrock Converse API|\
        @ref bedrockrestclientintro "BedrockRestClient"|\
        requires an AWS region (\c provider_options.aws_region, a \
        region-qualified \c url, or \c AWS_REGION / \c AWS_DEFAULT_REGION in \
        the environment); no structured output; a streamed request delivers \
        the complete response as one event
    |\c cohere|Cohere's v2 chat API|\
        @ref cohererestclientintro "CohereRestClient"|\
        requires \c api_key; no streaming or multimodal input
    |\c deepseek|DeepSeek|\
        @ref deepseekrestclientintro "DeepSeekRestClient"|\
        OpenAI-compatible
    |\c fireworks|Fireworks AI|\
        @ref fireworksrestclientintro "FireworksRestClient"|\
        OpenAI-compatible
    |\c grok|xAI Grok|\
        @ref grokrestclientintro "GrokRestClient"|\
        OpenAI-compatible
    |\c groq|Groq|\
        @ref groqrestclientintro "GroqRestClient"|\
        OpenAI-compatible; requires a model, as there is no default model
    |\c mistral|Mistral AI|\
        @ref mistralrestclientintro "MistralRestClient"|\
        OpenAI-compatible
    |\c ollama|Ollama|\
        @ref ollamarestclientintro "OllamaRestClient"|\
        OpenAI-compatible; uses \c http://localhost:11434 by default; \
        requires a model, as there is no default model
    |\c perplexity|Perplexity|\
        @ref perplexityrestclientintro "PerplexityRestClient"|\
        OpenAI-compatible; no multimodal input
    |\c together|Together AI|\
        @ref togetherrestclientintro "TogetherRestClient"|\
        OpenAI-compatible

    Modes for hosted services use the service's public URL when \c url is not
    set.  @ref AbstractLlmProviderFactory::getInfo() on the factory returned by
    @ref LlmProviderRegistry::getFactoryEx() describes the features of a mode,
    such as streaming, tool, structured output, and multimodal support.

    Additional modes can be added by registering new factories via
    @ref LlmProviderRegistry::registerFactory().

    Thread-safe: provider implementations are responsible for any
    underlying connection lifecycle and concurrency.

    @par Example: Create an HTTP backend and get a completion
    @code{.py}
%modern
%requires QoreLlmUtils

LlmBackend llm(<LlmBackendConfig>{
    "mode": "http",
    "url": "http://localhost:8080",
    "model": "my-model",
});
hash<LlmCompletionResult> result = llm.complete(
    "You are a helpful assistant.",
    "What are the main benefits of cloud computing?",
);
printf("Response: %s\n", result.content);
    @endcode
*/
public class LlmBackend {
    public {
        #! Caller-owned controls consumed by the OpenAI-compatible facade, never sent to a provider
        /** Callers can inspect this contract before relying on a control to bound billed work. */
        const SupportedFacadeControls = ("max_retries", "tool_repair_enabled", "stream_progress", "cancellation");
    }
    private {
        #! The failure description of a forced-tool JSON repair of a response without the required tool call
        const RequiredToolNoOutputDescription = "The previous response returned no content and no function call even "
            "though a tool call was required.";
        #! The failure description of a forced-tool JSON repair of a malformed function call
        const MalformedFunctionCallDescription = "The previous forced function-call response was malformed.";
        #! Minimum visible-output budget for a schema-constrained forced-tool retry
        const ForcedToolJsonRetryMinOutputTokens = 2048;
        #! Errors meaning a forced-tool JSON repair was not satisfied by the provider
        /** The repair asks for raw arguments under a synthesized strict output
            schema that the caller never requested.  A provider that answers it
            with prose or with a differently-shaped object has simply failed to
            satisfy the repair; reporting that as a fatal error would abandon a
            turn the caller can still recover with the structural retry.
        */
        const ForcedToolJsonRetryUnsatisfiedErrors = {
            # the repair response is not an instance of the requested schema
            "OPENAI-STRUCTURED-OUTPUT-ERROR": True,
            # the repair response is not JSON at all (ordinary prose)
            "JSON-PARSE-ERROR": True,
            # the forced tool's parameters cannot be expressed as a strict
            # output schema, so this repair cannot be made at all
            "OPENAI-STRICT-SCHEMA-ERROR": True,
        };
        #! The backend mode string (matches @ref LlmBackendConfig::mode)
        string mode;
        #! Backend configuration, retained for telemetry observer defaults
        hash<LlmBackendConfig> config_h;
        #! The provider implementation looked up from @ref LlmProviderRegistry
        AbstractLlmProvider provider;
    }

    #! Removes reasoning prefixes and an enclosing code fence from completed response text
    /** Recognizes leading @c &lt;think&gt; blocks, including multiple blocks. An
        unterminated leading block contains no visible answer and returns an
        empty string. A single enclosing triple-backtick fence is removed;
        Markdown containing multiple code blocks is preserved.

        Literal tags inside the answer, JSON strings, or fenced code are not
        treated as reasoning. Ordinary text is returned unchanged, including
        whitespace; indentation inside an enclosing fence is preserved.

        This operates on completed text, not individual streaming deltas.
        Vendor-native thinking blocks and signatures remain the provider
        adapter's responsibility and are not text to be stripped.

        @param text completed model response text
        @return visible response text without the recognized wrappers
    */
    static string cleanResponseText(string text) {
        string rv = text;
        string candidate = trim(rv);
        while (candidate.startsWith("<think>")) {
            int end = candidate.find("</think>", 7);
            if (end < 0) {
                return "";
            }
            candidate = trim(candidate.substr(end + 8));
            rv = candidate;
        }

        list<string> lines = candidate.split("\n");
        if (lines.size() >= 2
                && trim(lines[0]) =~ /^```[a-zA-Z0-9_+#.-]*$/
                && trim(lines[-1]) == "```") {
            for (int i = 1; i < lines.size() - 1; ++i) {
                if (trim(lines[i]).startsWith("```")) {
                    return rv;
                }
            }
            string content = regex_subst(candidate,
                "^```[a-zA-Z0-9_+#.-]*[ \\t]*\\r?\\n", "");
            return regex_subst(content, "(?:\\r?\\n)?[ \\t]*```$", "");
        }
        if (lines.size() == 1 && candidate.startsWith("```")
                && candidate.endsWith("```") && candidate.length() >= 6) {
            string content = candidate.substr(3, candidate.length() - 6);
            if (content.find("```") < 0) {
                return content;
            }
        }
        return rv;
    }

    #! Cleans completed assistant text in an OpenAI-compatible response
    /** Applies @ref cleanResponseText() to string @c message.content values
        in every choice. The response shape, tool arguments, reasoning
        metadata, usage, null or multipart content, and streaming deltas are
        preserved. The input hash is not modified.

        @param response completed OpenAI-compatible response
        @return response with cleaned assistant text
    */
    static hash<auto> cleanChatCompletionResponse(hash<auto> response) {
        hash<auto> rv = {};
        rv += response;
        if (rv.choices.typeCode() == NT_LIST) {
            for (int i = 0; i < rv.choices.size(); ++i) {
                auto message = rv.choices[i].message;
                if (message.typeCode() == NT_HASH
                        && (!message.role.val() || message.role == "assistant")
                        && message.content.typeCode() == NT_STRING) {
                    rv.choices[i].message.content = cleanResponseText(message.content);
                }
            }
        }
        return rv;
    }

    #! Creates an LlmBackend with the given configuration
    /** Resolves the provider factory for @ref LlmBackendConfig::mode via
        @ref LlmProviderRegistry::getFactoryEx(); the resulting provider
        is responsible for any further configuration validation.

        @param config an @ref LlmBackendConfig hash specifying the backend
            and parameters

        @throw LLM-CONFIG-ERROR the mode is unknown, the provider's required
            fields are missing, or the provider module cannot be loaded
        @throw LLM-DEPENDENCY-ERROR required modules are not available
    */
    constructor(hash<LlmBackendConfig> config) {
        mode = config.mode;
        config_h = config;
        AbstractLlmProviderFactory factory = LlmProviderRegistry::getFactoryEx(mode);
        # sandboxed code that owns this object owns the provider too, if it has the configuration that this code gave;
        # the provider of a backend of trusted code that serves sandboxed code remains the host's
        provider = SandboxManager::isObjectOwnedByCaller(self)
            ? AbstractLlmProvider::createForCaller(factory, config)
            : factory.create(config);
    }

    /** @return the configured backend mode string */
    string getMode() {
        return mode;
    }

    /** @return the configured model name, or @ref nothing if none was set */
    *string getModel() {
        return provider.getModel();
    }

    /** @return the underlying @ref AbstractLlmProvider instance — exposed
        for advanced callers that need provider-specific metadata; in
        normal use the facade methods on this class are sufficient
    */
    AbstractLlmProvider getProvider() {
        return provider;
    }

    #! Returns the retry record of an error that a call raised, or @ref nothing if it has none
    /** A provider that retries a failed request (see @ref AbstractLlmProvider::withRetry()) gives the error that the
        request ends with a record of the call's attempts, as @c retry in its argument; the provider raises that
        error as the cause of its own (\c LLM-ERROR, whose argument is the cause's @ref Qore::ExceptionInfo
        "ExceptionInfo").  This method returns the record from the error, or from the first error of its cause chain
        that has one: the errors that are the arguments of the errors, and their chained errors
        (\c next).

        The record has the keys:

        |!Key|!Type|!Description
        |\c attempts|\c int|the number of requests made
        |\c waits_ms|\c list<int>|each wait taken before a retry, in milliseconds
        |\c failures|\c list<hash>|for each failed request: its \c status, the provider's \c provider_code, \
            \c quota_detail and \c retry_after_ms (each only when present)
        |\c stopped|\c string|why no further request was made: \c not_retryable, \c retries_spent, \
            \c deadline or \c retry_after_too_long

        A program can use it to fail over to another provider at once when the provider asks for a wait longer than
        the request timeout (\c retry_after_too_long), and to wait itself when the retries were spent.

        @param ex the error that a call of this class or of its provider raised

        @return the retry record, or @ref nothing if neither the error nor its causes have one

        @par Example
        @code{.py}
try {
    hash<LlmCompletionResult> res = llm.complete(system_prompt, user_prompt);
} catch (hash<ExceptionInfo> ex) {
    *hash<auto> retry = LlmBackend::getRetryRecord(ex);
    if (retry.stopped == "retry_after_too_long") {
        # use another provider
    }
}
        @endcode

        @see @ref qorellmutils_retries
    */
    static *hash<auto> getRetryRecord(hash<ExceptionInfo> ex) {
        # untyped copies of the errors, whose missing members can be read; the outermost error is searched first
        list<hash<auto>> errors = ({} + ex,);
        # a bound on the errors searched, as an argument can be any hash
        for (int i = 0; i < errors.size() && i < 64; ++i) {
            hash<auto> error = errors[i];
            if (error.arg.typeCode() == NT_HASH) {
                hash<auto> arg = {} + error.arg;
                if (arg.retry.typeCode() == NT_HASH) {
                    return arg.retry;
                }
                # an argument that is an error is the cause of the error
                if (arg.err.typeCode() == NT_STRING && arg.hasKey("desc")) {
                    push errors, arg;
                }
            }
            if (error.next.typeCode() == NT_HASH) {
                push errors, {} + error.next;
            }
        }
    }

    #! Makes a single-turn completion call
    /** @param system_prompt the system prompt that defines the LLM's role
        @param user_prompt the user message / input text
        @param output_schema optional JSON schema for structured output
        @param opts per-call request overrides

        @return an @ref LlmCompletionResult hash with content and usage

        @throw LLM-ERROR the completion request failed
    */
    hash<LlmCompletionResult> complete(string system_prompt, string user_prompt,
            *hash<auto> output_schema, *hash<LlmRequestOptions> opts) {
        date started = now_us();
        *hash<LlmTelemetryObserver> observer = getTelemetryObserver(opts);
        *LlmAttemptTracker attempt_tracker = createAttemptTracker(observer, "complete", opts);
        *hash<auto> request;
        if (observer) {
            request = LlmTelemetry::completionRequestSummary(
                system_prompt, user_prompt, output_schema, opts);
            notifyTelemetry(observer, "start", "complete", opts, {
                "request": request,
            });
        }
        try {
            hash<LlmCompletionResult> response = provider.complete(system_prompt,
                user_prompt, output_schema, withRetryTelemetry(observer, "complete", opts, attempt_tracker));
            if (attempt_tracker) {
                attempt_tracker.finishSuccess(response.usage);
            }
            if (observer) {
                notifyTelemetry(observer, "end", "complete", opts, {
                    "request": request,
                    "response": LlmTelemetry::completionResponseSummary(response),
                    "stop_reason": response.stop_reason,
                    "usage": response.usage ? LlmTelemetry::normalizeUsage(response.usage) : NOTHING,
                    "raw_usage": response.usage ?: NOTHING,
                    "status": "ok",
                    "latency_ms": elapsedMs(started),
                });
            }
            return response;
        } catch (hash<ExceptionInfo> ex) {
            *hash<auto> rejected_usage;
            if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("_qore_llm_response")) {
                rejected_usage = ex.arg._qore_llm_response.usage;
            }
            if (attempt_tracker) {
                attempt_tracker.finishError(ex, False, rejected_usage);
            }
            if (observer) {
                notifyTelemetry(observer, "error", "complete", opts, {
                    "raw_usage": rejected_usage,
                    "usage": rejected_usage ? LlmTelemetry::normalizeUsage(rejected_usage) : NOTHING,
                    "request": request,
                    "status": "error",
                    "latency_ms": elapsedMs(started),
                    "error": LlmTelemetry::errorInfo(ex),
                });
            }
            rethrow;
        }
    }

    #! Returns the options of a non-streaming call with its deadline: the time by which the call, with every retry
    #! and repair request in it, must be done (LlmRequestOptions::deadline), set from the call's timeout unless given
    #! (a stream is bounded by its own read timeouts instead, and may run longer than one request timeout)
    private hash<LlmRequestOptions> withCallDeadline(*hash<LlmRequestOptions> opts) {
        hash<LlmRequestOptions> rv = opts ?? <LlmRequestOptions>{};
        if (!rv.deadline) {
            rv.deadline = now_us() + milliseconds(provider.getRequestTimeoutMs(rv));
        }
        return rv;
    }

    #! Multi-turn chat with optional tool calling
    /** Sends a list of messages (including conversation history and tool
        results) to the LLM, optionally with tool definitions that the LLM
        can choose to call.

        @param messages list of @ref ChatMessage hashes forming the conversation
        @param tools optional list of @ref ToolDefinition hashes the LLM can call
        @param opts per-call request overrides

        @return a @ref ChatResponse hash with stop_reason, content, and optional tool_calls

        @throw LLM-ERROR the chat request failed
    */
    hash<ChatResponse> chat(list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools, *hash<LlmRequestOptions> opts) {
        date started = now_us();
        *LlmAttemptTracker shared_attempt_tracker = takeAttemptTracker(\opts);
        opts = withCallDeadline(opts);
        *hash<LlmTelemetryObserver> observer = getTelemetryObserver(opts);
        *LlmAttemptTracker attempt_tracker = shared_attempt_tracker
            ?? createAttemptTracker(observer, "chat", opts);
        *hash<auto> request;
        if (observer) {
            request = LlmTelemetry::chatRequestSummary(messages, tools, opts, False);
            notifyTelemetry(observer, "start", "chat", opts, {
                "request": request,
            });
        }
        try {
            hash<ChatResponse> response = provider.chat(messages, tools,
                withRetryTelemetry(observer, "chat", opts, attempt_tracker));
            if (attempt_tracker) {
                attempt_tracker.finishSuccess(response.usage, response.model);
            }
            if (observer) {
                notifyChatEnd(observer, opts, request, response, started);
            }
            return response;
        } catch (hash<ExceptionInfo> ex) {
            if (attempt_tracker) {
                *hash<auto> rejected_usage;
                if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("_qore_llm_response")) {
                    rejected_usage = ex.arg._qore_llm_response.usage;
                }
                attempt_tracker.finishError(ex, False, rejected_usage);
            }
            if (observer) {
                notifyCallError(observer, "chat", opts, request, ex, started);
            }
            rethrow;
        }
    }

    #! Reports the end of a chat call to the telemetry observer
    private notifyChatEnd(*hash<LlmTelemetryObserver> observer, hash<LlmRequestOptions> opts, hash<auto> request,
            hash<ChatResponse> response, date started) {
        notifyTelemetry(observer, "end", "chat", opts, {
            "request": request,
            "response": LlmTelemetry::chatResponseSummary(response),
            "usage": response.usage ? LlmTelemetry::normalizeUsage(response.usage) : NOTHING,
            "raw_usage": response.usage ?: NOTHING,
            "status": "ok",
            "stop_reason": response.stop_reason,
            "response_id": response.id,
            "model": response.model,
            "latency_ms": elapsedMs(started),
        });
    }

    #! Reports the error of a call to the telemetry observer
    private notifyCallError(*hash<LlmTelemetryObserver> observer, string operation, *hash<LlmRequestOptions> opts,
            hash<auto> request, hash<ExceptionInfo> ex, date started, *hash<auto> extra) {
        *hash<auto> rejected_usage;
        if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("_qore_llm_response")) {
            rejected_usage = ex.arg._qore_llm_response.usage;
        }
        notifyTelemetry(observer, "error", operation, opts, {
            "raw_usage": rejected_usage,
            "usage": rejected_usage ? LlmTelemetry::normalizeUsage(rejected_usage) : NOTHING,
            "request": request,
            "status": "error",
            "latency_ms": elapsedMs(started),
        } + extra + {
            "error": LlmTelemetry::errorInfo(ex),
        });
    }

    #! Streams a chat completion via Server-Sent Events (SSE)
    /** Sends a chat request with \c stream=true and returns events as they
        arrive. Each event contains a text delta — the incremental text
        generated so far. Use this for real-time chat interfaces where you
        want to show the response as it's being generated.

        @param messages list of @ref ChatMessage hashes
        @param callback code called for each streaming event with a
            @ref ChatStreamEvent hash; called with \c done=True when complete
        @param tools optional tool definitions
        @param opts per-call request overrides

        @throw LLM-ERROR the request failed or streaming is not supported
            by the provider

        @par Example: Stream a response
        @code{.py}
%modern
%requires QoreLlmUtils

LlmBackend llm(<LlmBackendConfig>{"mode": "http", "url": "http://localhost:8080",
    "model": "my-model"});
llm.chatStream(
    (<ChatMessage>{"role": "user", "content": "Tell me a story"},),
    sub (hash<ChatStreamEvent> event) {
        if (event.delta) {
            print(event.delta);
        }
        if (event.done) {
            printf("\n[done]\n");
        }
    },
);
        @endcode
    */
    chatStream(list<hash<ChatMessage>> messages,
            code<nothing(hash<ChatStreamEvent>)> callback,
            *list<hash<ToolDefinition>> tools, *hash<LlmRequestOptions> opts) {
        *LlmAttemptTracker shared_attempt_tracker = takeAttemptTracker(\opts);
        hash<auto> telemetry = startStreamTelemetry(messages, tools, opts, shared_attempt_tracker);
        try {
            if (opts.cancellation && opts.cancellation.isCancelled()) {
                *string reason = opts.cancellation.getReason();
                throw "LLM-CANCELLED", sprintf("the LLM request was cancelled%s", reason.val() ? ": " + reason : ""),
                    {"reason": reason, "request_sent": False};
            }
            provider.chatStream(messages, sub (hash<ChatStreamEvent> event) {
                notifyStreamDelta(\telemetry, event);
                try {
                    callback(event);
                } catch (hash<ExceptionInfo> cb_ex) {
                    telemetry.caller_callback_error = True;
                    rethrow;
                }
            }, tools, withRetryTelemetry(telemetry.observer, "chat_stream", opts, telemetry.attempt_tracker));
            notifyStreamEnd(telemetry);
        } catch (hash<ExceptionInfo> ex) {
            notifyStreamError(telemetry, ex);
            rethrow;
        }
    }

    #! Starts the telemetry of a stream: reports its start and returns its state
    private hash<auto> startStreamTelemetry(list<hash<ChatMessage>> messages, *list<hash<ToolDefinition>> tools,
            *hash<LlmRequestOptions> opts, *LlmAttemptTracker shared_attempt_tracker) {
        *hash<LlmTelemetryObserver> observer = getTelemetryObserver(opts);
        if (!observer && !shared_attempt_tracker) {
            return {
                "observer": NOTHING,
                "attempt_tracker": NOTHING,
                "delta_count": 0,
                "caller_callback_error": False,
            };
        }
        hash<auto!> telemetry = {
            "started": now_us(),
            "first_delta": NOTHING,
            "delta_count": 0,
            "caller_callback_error": False,
            "last_usage": NOTHING,
            "stop_reason": NOTHING,
            "response_id": NOTHING,
            "response_model": NOTHING,
            "observer": observer,
            "attempt_tracker": shared_attempt_tracker
                ?? createAttemptTracker(observer, "chat_stream", opts),
            "opts": opts,
            "request": observer ? LlmTelemetry::chatRequestSummary(messages, tools, opts, True) : NOTHING,
        };
        if (observer) {
            telemetry.state = newOpenAiStreamState(NOTHING);
            notifyTelemetry(telemetry.observer, "start", "chat_stream", opts, {
                "request": telemetry.request,
            });
        }
        return telemetry;
    }

    #! Reports an event of a stream to the telemetry observer
    private notifyStreamDelta(reference<hash<auto>> telemetry, hash<ChatStreamEvent> event) {
        ++telemetry.delta_count;
        if (!telemetry.observer) {
            return;
        }
        if (!telemetry.first_delta) {
            telemetry.first_delta = now_us();
        }
        if (event.raw.typeCode() == NT_HASH) {
            # the provider hook reads its own event shape (e.g. Gemini usageMetadata and
            # candidates[0].finishReason, or Anthropic message_start and message_delta)
            hash<auto> telemetry_state = telemetry.state;
            updateStreamState(\telemetry_state, event);
            telemetry.state = telemetry_state;
            if (telemetry_state.usage.typeCode() == NT_HASH) {
                telemetry.last_usage = cast<hash>(telemetry_state.usage);
            }
            telemetry.response_id = telemetry_state.id;
            telemetry.response_model = telemetry_state.model;
            telemetry.stop_reason = telemetry_state.finish_reason;
        }
        notifyTelemetry(telemetry.observer, "stream_delta", "chat_stream", telemetry.opts, {
            "request": telemetry.request,
            "stream_delta": LlmTelemetry::streamDeltaSummary(event,
                telemetry.delta_count),
            "usage": telemetry.last_usage
                ? LlmTelemetry::normalizeUsage(telemetry.last_usage) : NOTHING,
            "raw_usage": telemetry.last_usage,
            "response_id": telemetry.response_id,
            "model": telemetry.response_model,
            "time_to_first_delta_ms": telemetry.first_delta
                ? (telemetry.first_delta - telemetry.started).durationMicroseconds()
                    / 1000
                : NOTHING,
        });
    }

    #! Reports the end of a stream to the telemetry observer
    private notifyStreamEnd(hash<auto> telemetry) {
        if (telemetry.attempt_tracker) {
            telemetry.attempt_tracker.finishSuccess(telemetry.last_usage, telemetry.response_model);
        }
        if (!telemetry.observer) {
            return;
        }
        notifyTelemetry(telemetry.observer, "end", "chat_stream", telemetry.opts, {
            "request": telemetry.request,
            "response": {
                "stream_delta_count": telemetry.delta_count,
            },
            "usage": telemetry.last_usage
                ? LlmTelemetry::normalizeUsage(telemetry.last_usage) : NOTHING,
            "raw_usage": telemetry.last_usage,
            "status": "ok",
            "stop_reason": telemetry.stop_reason,
            "response_id": telemetry.response_id,
            "model": telemetry.response_model,
            "latency_ms": elapsedMs(telemetry.started),
            "time_to_first_delta_ms": telemetry.first_delta
                ? (telemetry.first_delta - telemetry.started).durationMicroseconds() / 1000
                : NOTHING,
        });
    }

    #! Reports the error of a stream to the telemetry observer
    private notifyStreamError(hash<auto> telemetry, hash<ExceptionInfo> ex) {
        if (telemetry.attempt_tracker) {
            telemetry.attempt_tracker.finishError(ex, telemetry.delta_count > 0, telemetry.last_usage,
                telemetry.caller_callback_error ?? False);
        }
        if (!telemetry.observer) {
            return;
        }
        notifyCallError(telemetry.observer, "chat_stream", telemetry.opts, telemetry.request, ex,
            telemetry.started, {
                "time_to_first_delta_ms": telemetry.first_delta
                    ? (telemetry.first_delta - telemetry.started).durationMicroseconds() / 1000
                    : NOTHING,
            });
    }

    #! Streams a chat completion and returns the accumulated response
    /** Streams the request like @ref chatStream(), passes each event to
        @a on_event, and returns the response accumulated from the events.
        Text, tool calls, the finish reason, usage, and reasoning blocks are
        collected through the provider's stream hooks
        (@ref AbstractLlmProvider::updateOpenAiStreamStateFromRaw() and
        @ref AbstractLlmProvider::getOpenAiToolCallDeltas()), so the result has
        the same form for every provider, whatever its native event format.

        @param messages conversation history
        @param on_event optional callback receiving each event as it arrives
        @param tools optional tool definitions
        @param opts optional per-call overrides

        @return the accumulated response:
        - \c content: the complete text
        - \c tool_calls: the complete tool calls; arguments that are not a JSON
          object are returned in the \c _raw key of the arguments hash
        - \c stop_reason: normalized values \c "end_turn", \c "tool_use",
          \c "max_tokens", or \c "content_filter", or any unrecognized
          provider reason passed through verbatim (defaults to \c "end_turn"
          if the provider omitted a finish reason)
        - \c usage, \c id, \c model, \c provider_diagnostics, and
          \c reasoning_blocks when the provider reports them
        - \c raw: the last provider-native event

        @throw LLM-ERROR the backend call failed

        @par Example
        @code{.py}
hash<ChatResponse> resp = llm.chatStreamCollect(messages, sub (hash<ChatStreamEvent> event) {
    if (event.delta.val()) {
        print(event.delta);
    }
}, tools);
if (resp.stop_reason == "tool_use") {
    # run resp.tool_calls
}
        @endcode
    */
    hash<ChatResponse> chatStreamCollect(list<hash<ChatMessage>> messages,
            *code<nothing(hash<ChatStreamEvent>)> on_event,
            *list<hash<ToolDefinition>> tools, *hash<LlmRequestOptions> opts) {
        hash<auto> state = newOpenAiStreamState(provider.getRequestModel(opts), exists opts.output_schema);
        *hash<auto> last_raw;
        chatStream(messages, sub (hash<ChatStreamEvent> event) {
            chatStreamEventToOpenAiChunk(\state, event);
            if (event.raw) {
                last_raw = event.raw;
            }
            if (on_event) {
                on_event(event);
            }
        }, tools, opts);
        return streamStateToChatResponse(state, last_raw);
    }

    #! OpenAI-compatible chat-completions facade
    /** Accepts an OpenAI \c /v1/chat/completions-style request body, dispatches
        it through this backend's native provider, and returns an
        OpenAI-compatible response hash.  This lets applications keep one
        external wire contract while using provider-native backends such as
        Gemini internally.

        @param body OpenAI-compatible chat-completions request
        @param call_opts per-call options given beside the body; see @ref LlmFacadeCallOptions

        @note Pass an @ref LlmCancellation object as \c cancellation in \a call_opts (or in \a body) to stop this
            call from another thread: the request in flight is aborted at once, no retry or repair follows, and the
            call raises \c LLM-CANCELLED. The token stays local to this request and its repairs.

        @note The optional \c max_retries field is a provider-neutral Qore
            facade extension. It is consumed as a per-call transport retry
            override and is never forwarded in the provider-native wire body.

        @note Set the optional boolean \c tool_repair_enabled to \c False when the caller owns the budget for
            additional requests. The original response and usage are returned without automatic JSON or tool
            repair. The default is \c True. This facade control is separate from transport \c max_retries and is
            never forwarded to the provider. Supported controls are listed in \ref SupportedFacadeControls.

        @note A request that forces a tool but receives no tool call is
            repaired with a bounded retry sequence, reported in the response
            under \c provider_diagnostics.forced_tool_retry. A repair that the
            provider cannot satisfy — for example a tools-free JSON repair
            answered by a provider that can only emit native tool calls — is
            treated as "no repair" and followed by the next repair in the
            sequence; it is not an error.

        @note The optional \c cached_content field names the cached content resource of a provider with explicit
            prompt caching (see @ref LlmRequestOptions::cached_content).  The reasoning history of assistant
            messages (\c reasoning_blocks, or DeepSeek's \c reasoning_content) is passed back to the provider, and
            the response has the provider's \c created timestamp when the provider reports one.

        @return OpenAI-compatible chat-completions response

        @throw LLM-ERROR the backend call failed
        @throw LLM-CANCELLED the call was cancelled
        @throw LLM-REQUEST-ERROR the supplied \c cancellation is not an @ref LlmCancellation, or \a body and
            \a call_opts give different tokens
        @throw LLM-REQUEST-ERROR \c tool_repair_enabled is present and is not a boolean

        @par Example
        @code{.py}
LlmCancellation stop();
# another thread calls stop.cancel("stopped by the user")
hash<auto> rv = backend.chatCompletions(body, <LlmFacadeCallOptions>{"cancellation": stop});
        @endcode
    */
    hash<auto> chatCompletions(hash<auto> body, *hash<LlmFacadeCallOptions> call_opts) {
        bool tool_repair_enabled = toolRepairEnabled(body);
        hash<auto> parsed = parseOpenAiChatCompletionsRequest(body, call_opts);
        list<hash<ChatMessage>> messages =
            cast<list<hash<ChatMessage>>>(parsed.messages);
        *list<hash<ToolDefinition>> tools =
            cast<*list<hash<ToolDefinition>>>(parsed.tools);
        # one deadline for the whole call: its repair requests get only the time left
        hash<LlmRequestOptions> options = withCallDeadline(
            cast<hash<LlmRequestOptions>>(parsed.options));
        *string forced_tool_name = getForcedOpenAiToolName(body, tools);
        *LlmAttemptTracker attempt_tracker = createAttemptTracker(getTelemetryObserver(options), "chat", options);
        hash<ChatResponse> response = chat(messages, tools, withAttemptTracker(options, attempt_tracker));
        bool normal_end = endedNormally(response);
        hash<auto> rv = synthesizeOpenAiForcedToolCall(chatResponseToOpenAi(
            response, options.model ?? provider.getModel(), tools),
            normal_end, forced_tool_name, tools);
        if (tool_repair_enabled && shouldRetryForcedToolAsJson(rv, forced_tool_name)) {
            *hash<auto> retry = retryForcedToolAsJson(messages, tools, options,
                forced_tool_name, MalformedFunctionCallDescription, attempt_tracker, "malformed_function_call");
            if (retry) {
                if (openAiResponseHasToolCall(retry)) {
                    return attachOpenAiToolProtocolDiagnostics(
                        attachForcedToolRetryDiagnostics(retry, rv, retry,
                            True, True, "malformed_function_call"), body,
                        tools, options, False);
                }
                rv = attachForcedToolRetryDiagnostics(rv, rv, retry, False,
                    False, "malformed_function_call");
            }
        }
        if (tool_repair_enabled && shouldRetryRequiredToolNoOutput(rv, normal_end, body, tools)) {
            *hash<auto> retry = retryRequiredToolNoOutput(messages, tools,
                options, forced_tool_name, rv, attempt_tracker);
            if (retry) {
                if (openAiResponseHasToolCall(retry)
                        || openAiResponseHasMessageContent(retry)) {
                    return attachOpenAiToolProtocolDiagnostics(retry, body,
                        tools, options, False);
                }
                rv = retry;
            }
        }
        # Never return NOTHING (see chatCompletionsStream): coalesce to an
        # empty hash so the response is always well-typed for callers.
        return attachOpenAiToolProtocolDiagnostics(rv ?? {}, body, tools,
            options, False);
    }

    #! Streaming OpenAI-compatible chat-completions facade
    /** Accepts an OpenAI \c /v1/chat/completions-style request body, streams
        OpenAI-compatible chunks to @a delta_cb, and returns an accumulated
        OpenAI-compatible final response.

        @param body OpenAI-compatible chat-completions request
        @param delta_cb callback receiving OpenAI-compatible stream chunks
        @param call_opts per-call options given beside the body; see @ref LlmFacadeCallOptions

        @note Pass an @ref LlmCancellation object as \c cancellation in \a call_opts (or in \a body) to stop this
            call from another thread: the stream's connection is closed at once, also while the next event is
            awaited, no further chunk reaches \a delta_cb, no retry or repair follows, and the call raises
            \c LLM-CANCELLED. The token stays local to this request and its repairs.

        @note Set the optional boolean \c tool_repair_enabled to \c False when the caller owns the budget for
            additional requests. The original response and usage are returned without automatic JSON or tool
            repair. The default is \c True. This facade control is separate from transport \c max_retries and is
            never forwarded to the provider. Supported controls are listed in \ref SupportedFacadeControls.

        @note Set the optional boolean \c stream_progress to \c True to receive the raw provider events of a
            response that the provider holds back until it is complete (@ref LlmRequestOptions::stream_progress).
            They reach @a delta_cb as they arrive, marked with \c stream_progress set to \c True; they are
            unvalidated, are not part of the returned response, and are followed by the usual chunks once the
            response is complete.  An exception raised by @a delta_cb for such a chunk stops the response and is
            raised unchanged.  The control is never forwarded to the provider.

        @note A request that forces a tool but receives no tool call is
            repaired with a bounded retry sequence, reported in the response
            under \c provider_diagnostics.forced_tool_retry. A repair that the
            provider cannot satisfy — for example a tools-free JSON repair
            answered by a provider that can only emit native tool calls — is
            treated as "no repair" and followed by the next repair in the
            sequence; it is not an error.

        @return accumulated OpenAI-compatible final response

        @throw LLM-ERROR the backend call failed
        @throw LLM-CANCELLED the call was cancelled
        @throw LLM-REQUEST-ERROR the supplied \c cancellation is not an @ref LlmCancellation, or \a body and
            \a call_opts give different tokens
        @throw LLM-REQUEST-ERROR \c tool_repair_enabled or \c stream_progress is present and is not a boolean
    */
    hash<auto> chatCompletionsStream(hash<auto> body,
            code<nothing(hash<auto>)> delta_cb, *hash<LlmFacadeCallOptions> call_opts) {
        bool tool_repair_enabled = toolRepairEnabled(body);
        bool stream_progress = facadeFlag(body, "stream_progress", False);
        hash<auto> parsed = parseOpenAiChatCompletionsRequest(body, call_opts);
        list<hash<ChatMessage>> messages =
            cast<list<hash<ChatMessage>>>(parsed.messages);
        *list<hash<ToolDefinition>> tools =
            cast<*list<hash<ToolDefinition>>>(parsed.tools);
        hash<LlmRequestOptions> options =
            cast<hash<LlmRequestOptions>>(parsed.options);
        if (stream_progress) {
            # held-back raw output goes to the caller as it arrives, marked, and is never accumulated
            options.stream_progress = sub (hash<ChatStreamEvent> event) {
                if (event.raw.typeCode() == NT_HASH) {
                    delta_cb(event.raw + {"stream_progress": True});
                }
            };
        }
        hash<auto> state = newOpenAiStreamState(options.model
            ?? provider.getModel(), exists options.output_schema);
        *LlmAttemptTracker attempt_tracker = createAttemptTracker(getTelemetryObserver(options),
            "chat_stream", options);
        chatStream(messages, sub (hash<ChatStreamEvent> event) {
            *hash<auto> chunk = chatStreamEventToOpenAiChunk(\state, event);
            if (chunk) {
                delta_cb(chunk);
            }
        }, tools, withAttemptTracker(options, attempt_tracker));
        *string forced_tool_name = getForcedOpenAiToolName(body, tools);
        bool normal_end = streamEndedNormally(state);
        hash<auto> rv = synthesizeOpenAiForcedToolCall(
            streamStateToOpenAiResponse(state), normal_end,
            forced_tool_name, tools);
        if (tool_repair_enabled && shouldRetryForcedToolAsJson(rv, forced_tool_name)) {
            *hash<auto> retry = retryForcedToolAsJson(messages, tools, options,
                forced_tool_name, MalformedFunctionCallDescription, attempt_tracker, "malformed_function_call");
            if (retry) {
                if (openAiResponseHasToolCall(retry)) {
                    return attachOpenAiToolProtocolDiagnostics(
                        attachForcedToolRetryDiagnostics(retry, rv, retry,
                            True, True, "malformed_function_call"), body,
                        tools, options, True);
                }
                rv = attachForcedToolRetryDiagnostics(rv, rv, retry, False,
                    False, "malformed_function_call");
            }
        }
        if (tool_repair_enabled && shouldRetryRequiredToolNoOutput(rv, normal_end, body, tools)) {
            *hash<auto> retry = retryRequiredToolNoOutput(messages, tools,
                options, forced_tool_name, rv, attempt_tracker);
            if (retry) {
                if (openAiResponseHasToolCall(retry)
                        || openAiResponseHasMessageContent(retry)) {
                    return attachOpenAiToolProtocolDiagnostics(retry, body,
                        tools, options, True);
                }
                rv = retry;
            }
        }
        # Never return NOTHING: if the upstream produced no usable response
        # (e.g. an empty stream — assigning a NOTHING expression to a typed
        # hash<auto> leaves it NOTHING until this return's type check), return
        # an empty hash so callers/metadata layers get a well-typed value
        # instead of a RUNTIME-TYPE-ERROR.
        return attachOpenAiToolProtocolDiagnostics(rv ?? {}, body, tools,
            options, True);
    }

    #! Returns @ref True if the provider's asynchronous calls hold no thread while they wait for the provider
    /** The asynchronous methods (@ref chatAsync(), @ref chatStreamAsync(), @ref chatCompletionsAsync() and
        @ref chatCompletionsStreamAsync()) work with every provider: a provider without an asynchronous transport
        runs its synchronous call in a thread of the call's executor, which it holds while it waits.  The Anthropic
        provider and the OpenAI-compatible providers (OpenAI, Azure OpenAI, DeepSeek, Fireworks, Grok, Groq,
        Mistral, Ollama, Perplexity, SGLang and Together) hold no thread.

        @return @ref True if the provider's asynchronous calls hold no thread while they wait

        @see @ref QoreLlmUtils::AbstractLlmProvider::supportsAsyncChat() "AbstractLlmProvider::supportsAsyncChat()"
    */
    bool supportsAsyncChat() {
        return provider.supportsAsyncChat();
    }

    #! Starts a multi-turn chat call that holds no thread while it waits for the provider
    /** The asynchronous form of @ref chat(): the same request, retries, telemetry events, errors and result, with
        the steps of the call run in threads of the executor given in \a async_opts.

        @param messages list of @ref ChatMessage hashes forming the conversation
        @param tools optional list of @ref ToolDefinition hashes the LLM can call
        @param opts per-call request overrides; when @ref LlmRequestOptions::cancellation is not given, the
        operation creates a token of its own, so that @ref LlmAsyncOperation::cancel() can stop the call
        @param async_opts the executor of the call and its optional completion callback

        @return the operation of the call; its result is a @ref ChatResponse

        @throw LLM-REQUEST-ERROR \a async_opts has no executor
    */
    LlmAsyncOperation chatAsync(list<hash<ChatMessage>> messages, *list<hash<ToolDefinition>> tools,
            *hash<LlmRequestOptions> opts, hash<LlmAsyncCallOptions> async_opts) {
        *LlmAttemptTracker shared_attempt_tracker = takeAttemptTracker(\opts);
        hash<LlmRequestOptions> call_opts = opts ?? <LlmRequestOptions>{};
        # Resolve observer and attempt tracker on the caller's thread so SandboxManager::isObjectOwnedByCaller(self)
        # checks the caller's Program rather than the executor thread (qore#9838, qore#10152)
        *LlmAttemptTracker attempt_tracker = shared_attempt_tracker
            ?? createAttemptTracker(getTelemetryObserver(call_opts), "chat", call_opts);
        LlmAsyncOperation op = LlmAsyncOperation::forCall(\call_opts, async_opts);
        op.post(sub () {
            startChatStep(op, messages, tools, call_opts, sub (hash<ChatResponse> response) {
                op.complete(response);
            }, NOTHING, attempt_tracker);
        });
        return op;
    }

    #! Starts a streamed chat call that holds no thread while it waits for the provider
    /** The asynchronous form of @ref chatStream(): the same request, events, telemetry events and errors.
        \a callback receives each event in order, in a thread of the executor given in \a async_opts, and never two
        at once; the operation is done after the final event or when the call fails, and its result is
        @ref nothing.

        @param messages list of @ref ChatMessage hashes
        @param callback receives each @ref ChatStreamEvent; an exception it raises ends the call with that error
        @param tools optional tool definitions
        @param opts per-call request overrides; when @ref LlmRequestOptions::cancellation is not given, the
        operation creates a token of its own
        @param async_opts the executor of the call and its optional completion callback

        @return the operation of the call

        @throw LLM-REQUEST-ERROR \a async_opts has no executor
    */
    LlmAsyncOperation chatStreamAsync(list<hash<ChatMessage>> messages,
            code<nothing(hash<ChatStreamEvent>)> callback, *list<hash<ToolDefinition>> tools,
            *hash<LlmRequestOptions> opts, hash<LlmAsyncCallOptions> async_opts) {
        *LlmAttemptTracker shared_attempt_tracker = takeAttemptTracker(\opts);
        hash<LlmRequestOptions> call_opts = opts ?? <LlmRequestOptions>{};
        *LlmAttemptTracker attempt_tracker = shared_attempt_tracker
            ?? createAttemptTracker(getTelemetryObserver(call_opts), "chat_stream", call_opts);
        LlmAsyncOperation op = LlmAsyncOperation::forCall(\call_opts, async_opts);
        op.post(sub () {
            startChatStreamStep(op, messages, callback, tools, call_opts, sub () {
                op.complete();
            }, attempt_tracker);
        });
        return op;
    }

    #! Asynchronous OpenAI-compatible chat-completions facade
    /** The asynchronous form of @ref chatCompletions(): the same request, transport retries, tool and structured
        output repairs, telemetry events, errors and response, without holding a thread while the provider is
        awaited.  The steps of the call run in threads of the executor given in \a async_opts; a retry waits on a
        timer of the async I/O controller, and a repair request is made when the response that needs it has been
        read.

        The request is checked before this method returns: an invalid request raises the error that
        @ref chatCompletions() raises, and no operation is started.

        @param body OpenAI-compatible chat-completions request
        @param async_opts the executor of the call and its optional completion callback
        @param call_opts per-call options given beside the body; see @ref LlmFacadeCallOptions.  A cancellation token
        given here (or in \a body) stops the call as it stops @ref chatCompletions(); without one, the operation
        creates its own, which @ref LlmAsyncOperation::cancel() cancels

        @return the operation of the call; its result is the OpenAI-compatible response of @ref chatCompletions(),
        including its \c usage

        @throw LLM-REQUEST-ERROR the request is invalid (see @ref chatCompletions()), or \a async_opts has no executor

        @par Example
        @code{.py}
LlmThreadPoolExecutor executor(4);
LlmCancellation stop();
LlmAsyncOperation op = backend.chatCompletionsAsync(body, <LlmAsyncCallOptions>{
    "executor": executor,
    "on_complete": sub (LlmAsyncOperation op) {
        if (!op.isError()) {
            hash<auto> response = op.getResult();
            printf("tokens: %d\n", response.usage.total_tokens);
        }
    },
}, <LlmFacadeCallOptions>{"cancellation": stop});
        @endcode
    */
    LlmAsyncOperation chatCompletionsAsync(hash<auto> body, hash<LlmAsyncCallOptions> async_opts,
            *hash<LlmFacadeCallOptions> call_opts) {
        bool tool_repair_enabled = toolRepairEnabled(body);
        hash<auto> parsed = parseOpenAiChatCompletionsRequest(body, call_opts);
        list<hash<ChatMessage>> messages =
            cast<list<hash<ChatMessage>>>(parsed.messages);
        *list<hash<ToolDefinition>> tools =
            cast<*list<hash<ToolDefinition>>>(parsed.tools);
        # one deadline for the whole call: its repair requests get only the time left
        hash<LlmRequestOptions> options = withCallDeadline(
            cast<hash<LlmRequestOptions>>(parsed.options));
        LlmAsyncOperation op = LlmAsyncOperation::forCall(\options, async_opts);
        *LlmAttemptTracker attempt_tracker = createAttemptTracker(getTelemetryObserver(options), "chat", options);
        hash<auto> ctx = {
            "body": body,
            "messages": messages,
            "tools": tools,
            "options": options,
            "forced_tool_name": getForcedOpenAiToolName(body, tools),
            "tool_repair_enabled": tool_repair_enabled,
            "stream": False,
            "attempt_tracker": attempt_tracker,
        };
        op.post(sub () {
            startChatStep(op, messages, tools, options, sub (hash<ChatResponse> response) {
                bool normal_end = endedNormally(response);
                hash<auto> rv = synthesizeOpenAiForcedToolCall(chatResponseToOpenAi(
                    response, options.model ?? provider.getModel(), tools),
                    normal_end, ctx.forced_tool_name, tools);
                repairFacadeResponseAsync(op, ctx, rv, normal_end);
            }, NOTHING, attempt_tracker);
        });
        return op;
    }

    #! Asynchronous streaming OpenAI-compatible chat-completions facade
    /** The asynchronous form of @ref chatCompletionsStream(): the same request, chunks, repairs, telemetry events,
        errors and final response, without holding a thread while the provider is awaited.  \a delta_cb receives the
        chunks in order, in a thread of the executor given in \a async_opts, and never two at once.

        The request is checked before this method returns: an invalid request raises the error that
        @ref chatCompletionsStream() raises, and no operation is started.

        @param body OpenAI-compatible chat-completions request
        @param delta_cb receives the OpenAI-compatible stream chunks; an exception it raises ends the call with that
        error
        @param async_opts the executor of the call and its optional completion callback
        @param call_opts per-call options given beside the body; see @ref LlmFacadeCallOptions

        @return the operation of the call; its result is the accumulated OpenAI-compatible response of
        @ref chatCompletionsStream()

        @throw LLM-REQUEST-ERROR the request is invalid (see @ref chatCompletionsStream()), or \a async_opts has no
        executor
    */
    LlmAsyncOperation chatCompletionsStreamAsync(hash<auto> body, code<nothing(hash<auto>)> delta_cb,
            hash<LlmAsyncCallOptions> async_opts, *hash<LlmFacadeCallOptions> call_opts) {
        bool tool_repair_enabled = toolRepairEnabled(body);
        bool stream_progress = facadeFlag(body, "stream_progress", False);
        hash<auto> parsed = parseOpenAiChatCompletionsRequest(body, call_opts);
        list<hash<ChatMessage>> messages =
            cast<list<hash<ChatMessage>>>(parsed.messages);
        *list<hash<ToolDefinition>> tools =
            cast<*list<hash<ToolDefinition>>>(parsed.tools);
        hash<LlmRequestOptions> options =
            cast<hash<LlmRequestOptions>>(parsed.options);
        if (stream_progress) {
            # held-back raw output goes to the caller as it arrives, marked, and is never accumulated
            options.stream_progress = sub (hash<ChatStreamEvent> event) {
                if (event.raw.typeCode() == NT_HASH) {
                    delta_cb(event.raw + {"stream_progress": True});
                }
            };
        }
        LlmAsyncOperation op = LlmAsyncOperation::forCall(\options, async_opts);
        hash<auto> state = newOpenAiStreamState(options.model
            ?? provider.getModel(), exists options.output_schema);
        *LlmAttemptTracker attempt_tracker = createAttemptTracker(getTelemetryObserver(options),
            "chat_stream", options);
        hash<auto> ctx = {
            "body": body,
            "messages": messages,
            "tools": tools,
            "options": options,
            "forced_tool_name": getForcedOpenAiToolName(body, tools),
            "tool_repair_enabled": tool_repair_enabled,
            "stream": True,
            "attempt_tracker": attempt_tracker,
        };
        op.post(sub () {
            startChatStreamStep(op, messages, sub (hash<ChatStreamEvent> event) {
                *hash<auto> chunk = chatStreamEventToOpenAiChunk(\state, event);
                if (chunk) {
                    delta_cb(chunk);
                }
            }, tools, options, sub () {
                bool normal_end = streamEndedNormally(state);
                hash<auto> rv = synthesizeOpenAiForcedToolCall(
                    streamStateToOpenAiResponse(state), normal_end,
                    ctx.forced_tool_name, tools);
                repairFacadeResponseAsync(op, ctx, rv, normal_end);
            }, attempt_tracker);
        });
        return op;
    }

    #! Runs a chat request as a step of an asynchronous operation, with the telemetry events of @ref chat()
    /** Must be called in a task of \a op.  \a next receives the response; the error of the request goes to
        \a error_cb, or ends the operation if not given.
    */
    private startChatStep(LlmAsyncOperation op, list<hash<ChatMessage>> messages, *list<hash<ToolDefinition>> tools,
            hash<LlmRequestOptions> opts, code<nothing(hash<ChatResponse>)> next,
            *code<nothing(hash<ExceptionInfo>)> error_cb, *LlmAttemptTracker shared_attempt_tracker) {
        date started = now_us();
        opts = withCallDeadline(opts);
        *hash<LlmTelemetryObserver> observer = getTelemetryObserver(opts);
        *LlmAttemptTracker attempt_tracker = shared_attempt_tracker
            ?? createAttemptTracker(observer, "chat", opts);
        *hash<auto> request;
        if (observer) {
            request = LlmTelemetry::chatRequestSummary(messages, tools, opts, False);
            notifyTelemetry(observer, "start", "chat", opts, {
                "request": request,
            });
        }
        *hash<LlmRequestOptions> provider_opts = withRetryTelemetry(observer, "chat", opts, attempt_tracker);
        provider.startChatAsync(op, messages, tools, provider_opts, sub (hash<ChatResponse> response) {
            if (attempt_tracker) {
                attempt_tracker.finishSuccess(response.usage, response.model);
            }
            if (observer) {
                notifyChatEnd(observer, opts, request, response, started);
            }
            next(response);
        }, sub (hash<ExceptionInfo> ex) {
            if (attempt_tracker) {
                *hash<auto> rejected_usage;
                if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("_qore_llm_response")) {
                    rejected_usage = ex.arg._qore_llm_response.usage;
                }
                attempt_tracker.finishError(ex, False, rejected_usage);
            }
            if (observer) {
                notifyCallError(observer, "chat", opts, request, ex, started);
            }
            if (error_cb) {
                error_cb(ex);
            } else {
                op.fail(ex);
            }
        });
    }

    #! Runs a streamed chat request as a step of an asynchronous operation, with the telemetry events of
    #! @ref chatStream()
    /** Must be called in a task of \a op.  \a next is called after the final event; the error of the request ends
        the operation.
    */
    private startChatStreamStep(LlmAsyncOperation op, list<hash<ChatMessage>> messages,
            code<nothing(hash<ChatStreamEvent>)> callback, *list<hash<ToolDefinition>> tools,
            hash<LlmRequestOptions> opts, code<nothing()> next, *LlmAttemptTracker shared_attempt_tracker) {
        hash<auto> telemetry = startStreamTelemetry(messages, tools, opts, shared_attempt_tracker);
        if (opts.cancellation && opts.cancellation.isCancelled()) {
            *string reason = opts.cancellation.getReason();
            hash<ExceptionInfo> cancel_ex = AbstractLlmProvider::makeException("LLM-CANCELLED",
                sprintf("the LLM request was cancelled%s", reason.val() ? ": " + reason : ""),
                {"reason": reason, "request_sent": False});
            notifyStreamError(telemetry, cancel_ex);
            op.fail(cancel_ex);
            return;
        }
        provider.startChatStreamAsync(op, messages, sub (hash<ChatStreamEvent> event) {
            notifyStreamDelta(\telemetry, event);
            try {
                callback(event);
            } catch (hash<ExceptionInfo> cb_ex) {
                telemetry.caller_callback_error = True;
                rethrow;
            }
        }, tools, withRetryTelemetry(telemetry.observer, "chat_stream", opts, telemetry.attempt_tracker), sub () {
            notifyStreamEnd(telemetry);
            next();
        }, sub (hash<ExceptionInfo> ex) {
            notifyStreamError(telemetry, ex);
            op.fail(ex);
        });
    }

    #! Applies the tool repairs of @ref chatCompletions() to a facade response as continuations, and ends the
    #! operation with the final response
    /** \a normal_end is the decision of endedNormally() or streamEndedNormally() for \a rv
    */
    private repairFacadeResponseAsync(LlmAsyncOperation op, hash<auto> ctx, hash<auto> rv, bool normal_end) {
        if (ctx.tool_repair_enabled && shouldRetryForcedToolAsJson(rv, ctx.forced_tool_name)) {
            retryForcedToolAsJsonAsync(op, ctx.messages, ctx.tools, ctx.options, ctx.forced_tool_name,
                    MalformedFunctionCallDescription, sub (*hash<auto> retry) {
                hash<auto> response = rv;
                if (retry) {
                    if (openAiResponseHasToolCall(retry)) {
                        op.complete(attachOpenAiToolProtocolDiagnostics(
                            attachForcedToolRetryDiagnostics(retry, rv, retry,
                                True, True, "malformed_function_call"), ctx.body,
                            ctx.tools, ctx.options, ctx.stream));
                        return;
                    }
                    response = attachForcedToolRetryDiagnostics(rv, rv, retry, False,
                        False, "malformed_function_call");
                }
                repairRequiredToolAsync(op, ctx, response, normal_end);
            }, ctx.attempt_tracker, "malformed_function_call");
            return;
        }
        repairRequiredToolAsync(op, ctx, rv, normal_end);
    }

    #! Applies the required-tool repair of @ref chatCompletions() as a continuation, and ends the operation
    private repairRequiredToolAsync(LlmAsyncOperation op, hash<auto> ctx, hash<auto> rv, bool normal_end) {
        if (ctx.tool_repair_enabled && shouldRetryRequiredToolNoOutput(rv, normal_end, ctx.body, ctx.tools)) {
            retryRequiredToolNoOutputAsync(op, ctx.messages, ctx.tools, ctx.options, ctx.forced_tool_name, rv,
                    sub (*hash<auto> retry) {
                hash<auto> response = rv;
                if (retry) {
                    if (openAiResponseHasToolCall(retry)
                            || openAiResponseHasMessageContent(retry)) {
                        op.complete(attachOpenAiToolProtocolDiagnostics(retry, ctx.body,
                            ctx.tools, ctx.options, ctx.stream));
                        return;
                    }
                    response = retry;
                }
                # never NOTHING (see chatCompletions())
                op.complete(attachOpenAiToolProtocolDiagnostics(response ?? {}, ctx.body, ctx.tools,
                    ctx.options, ctx.stream));
            }, ctx.attempt_tracker);
            return;
        }
        # never NOTHING (see chatCompletions())
        op.complete(attachOpenAiToolProtocolDiagnostics(rv ?? {}, ctx.body, ctx.tools,
            ctx.options, ctx.stream));
    }

    #! The asynchronous form of retryForcedToolAsJson(): \a next receives the repaired response or nothing
    private retryForcedToolAsJsonAsync(LlmAsyncOperation op, list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools, hash<LlmRequestOptions> options, *string forced_tool_name,
            string failure_description, code<nothing(*hash<auto>)> next,
            *LlmAttemptTracker attempt_tracker, string cause_reason = "malformed_function_call") {
        *hash<auto> retry = prepareForcedToolJsonRetry(messages, tools, options, forced_tool_name,
            failure_description);
        if (!retry) {
            next(NOTHING);
            return;
        }
        if (attempt_tracker) {
            attempt_tracker.setNextCause(LlmAttemptCause::Fallback, cause_reason, "chat");
        }
        startChatStep(op, retry.messages, NOTHING, retry.options, sub (hash<ChatResponse> retry_response) {
            next(finishForcedToolJsonRetry(retry_response, retry.options, tools, forced_tool_name));
        }, sub (hash<ExceptionInfo> ex) {
            if (!ForcedToolJsonRetryUnsatisfiedErrors{ex.err}) {
                op.fail(ex);
                return;
            }
            # an unsatisfied repair is "no repair", as in retryForcedToolAsJson()
            next(NOTHING);
        }, attempt_tracker);
    }

    #! The asynchronous form of retryRequiredToolNoOutput(): \a next receives the repaired response or nothing
    private retryRequiredToolNoOutputAsync(LlmAsyncOperation op, list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools, hash<LlmRequestOptions> options, *string forced_tool_name,
            hash<auto> original_response, code<nothing(*hash<auto>)> next,
            *LlmAttemptTracker attempt_tracker) {
        if (!tools) {
            next(NOTHING);
            return;
        }
        # the structural retry resends the tools (see retryRequiredToolNoOutput())
        code<nothing()> structural_retry = sub () {
            if (attempt_tracker) {
                attempt_tracker.setNextCause(LlmAttemptCause::Fallback, "required_tool_no_output", "chat");
            }
            startChatStep(op, getRequiredToolRetryMessages(messages), tools, options,
                    sub (hash<ChatResponse> retry_response) {
                next(finishRequiredToolRetry(retry_response, options, tools, forced_tool_name, original_response));
            }, NOTHING, attempt_tracker);
        };
        if (forced_tool_name.val()) {
            retryForcedToolAsJsonAsync(op, messages, tools, options, forced_tool_name,
                    RequiredToolNoOutputDescription, sub (*hash<auto> retry) {
                if (retry && openAiResponseHasToolCall(retry)) {
                    next(attachForcedToolRetryDiagnostics(retry,
                        original_response, retry, True, True,
                        "required_tool_no_output"));
                    return;
                }
                structural_retry();
            }, attempt_tracker, "required_tool_no_output");
            return;
        }
        structural_retry();
    }

    private *hash<LlmTelemetryObserver> getTelemetryObserver(
            *hash<LlmRequestOptions> opts) {
        return opts.telemetry_observer ?? config_h.telemetry_observer;
    }

    #! Allocates a per-call LlmAttemptTracker ONLY when observer listens for attempts (zero allocations otherwise)
    private *LlmAttemptTracker createAttemptTracker(*hash<LlmTelemetryObserver> observer, string operation,
            *hash<LlmRequestOptions> opts,
            enum<LlmAttemptCause> initial_cause = LlmAttemptCause::First,
            *string initial_cause_reason) {
        if (!LlmTelemetry::hasAttemptListener(observer)) {
            return NOTHING;
        }
        enum<LlmAttemptCause> cause = opts.attempt_cause ?? initial_cause;
        *string reason = opts.attempt_cause_reason ?? initial_cause_reason;
        return new LlmAttemptTracker(observer, operation, mode, getTelemetryModel(opts, NOTHING),
            getTelemetryContext(opts), config_h.url, observer.error_log_callback,
            opts.attempt_correlation_id, cause, reason);
    }

    #! Returns the options of a request of a facade call, with the attempt tracker that all requests of the call share
    /** It goes through the options so that the request is made by chat() or chatStream(), which a subclass can override
    */
    private hash<LlmRequestOptions> withAttemptTracker(hash<LlmRequestOptions> opts,
            *LlmAttemptTracker attempt_tracker) {
        if (attempt_tracker) {
            opts.attempt_state = {"backend": self.uniqueHash(), "tracker": attempt_tracker};
        }
        return opts;
    }

    #! Removes the attempt tracker of a facade call from the options and returns it, if this object set it
    private *LlmAttemptTracker takeAttemptTracker(reference<*hash<LlmRequestOptions>> opts) {
        *hash<auto> state = opts.attempt_state;
        if (!state) {
            return NOTHING;
        }
        opts.attempt_state = NOTHING;
        return state.backend === self.uniqueHash() && state.tracker instanceof LlmAttemptTracker
            ? cast<LlmAttemptTracker>(state.tracker)
            : NOTHING;
    }

    #! Returns the options that a call gives its provider, which reports its retries to the call's observer
    /** The provider's \c "retry" events (see @ref AbstractLlmProvider::nextRetryDelay()) are reported to
        \a observer, the observer of the call from @ref getTelemetryObserver(), whether it was given for the call or
        for the backend, with the operation, model and telemetry context of the other events of the call.

        @param observer the observer of the call
        @param operation the operation of the call's telemetry events
        @param opts the options of the call
        @param attempt_tracker the optional tracker that records failed attempts before retries

        @return \a opts unchanged if there is no observer, otherwise \a opts with an observer that reports the
        provider's retry events
    */
    private *hash<LlmRequestOptions> withRetryTelemetry(*hash<LlmTelemetryObserver> observer, string operation,
            *hash<LlmRequestOptions> opts, *LlmAttemptTracker attempt_tracker) {
        if (!observer) {
            return opts;
        }
        hash<LlmRequestOptions> rv = opts ?? <LlmRequestOptions>{};
        rv.telemetry_observer = <LlmTelemetryObserver>{
            "retry_callback": sub (hash<LlmTelemetryEvent> event) {
                if (attempt_tracker) {
                    attempt_tracker.recordRetryFailure(event.attributes ?? {},
                        AbstractLlmProvider::getCurrentRetryException());
                }
                notifyTelemetry(observer, "retry", operation, opts, {
                    "attributes": event.attributes,
                });
            },
        };
        if (attempt_tracker) {
            rv.transport_attempt_callback = attempt_tracker.getTransportCallback();
        }
        return rv;
    }

    private *hash<auto> getTelemetryContext(*hash<LlmRequestOptions> opts) {
        if (exists opts.telemetry_context) {
            return opts.telemetry_context;
        }
        # the context of the configuration belongs to the owner of this object: an observer that sandboxed code gives
        # with its call does not get it (qore#10152)
        if (opts.telemetry_observer && !SandboxManager::isObjectOwnedByCaller(self)) {
            return;
        }
        return config_h.telemetry_context;
    }

    private *string getTelemetryModel(*hash<LlmRequestOptions> opts,
            *string event_model) {
        return event_model ?? opts.model ?? provider.getModel();
    }

    private notifyTelemetry(*hash<LlmTelemetryObserver> observer,
            string type, string operation, *hash<LlmRequestOptions> opts,
            hash<auto> fields) {
        if (!observer) {
            return;
        }
        hash<LlmTelemetryEvent> event = <LlmTelemetryEvent>{
            "type": type,
            "operation": operation,
            "provider_mode": mode,
            "timestamp": now_us(),
        };
        *string model = getTelemetryModel(opts, fields.model);
        if (model.val()) {
            event.model = model;
        }
        *hash<auto> telemetry_context = getTelemetryContext(opts);
        if (telemetry_context) {
            event.telemetry_context = telemetry_context;
        }
        foreach string key in (("request", "response", "stream_delta",
                "usage", "raw_usage", "status", "stop_reason",
                "response_id", "latency_ms", "time_to_first_delta_ms",
                "error", "attributes")) {
            if (exists fields{key}) {
                event{key} = fields{key};
            }
        }
        LlmTelemetry::notify(observer, event);
    }

    private static int elapsedMs(date started) {
        return (now_us() - started).durationMicroseconds() / 1000;
    }

    #! Estimates the token count for a text string
    /** When a tokenizer is provided, returns the exact token count.
        Otherwise uses a heuristic of ~4 characters per token (typical
        for English text with GPT-style tokenizers).

        @param text the text to estimate
        @param tokenizer optional HuggingFace tokenizer for exact counting;
            pass a \c Tokenizer::HFTokenizer instance for accurate results

        @return token count (exact with tokenizer, approximate without)
    */
    static int estimateTokens(string text, *auto tokenizer) {
        if (tokenizer) {
            try {
                hash<auto> enc = call_object_method(tokenizer, "encode", text);
                return enc.input_ids.size();
            } catch () {
                # Fall through to heuristic
            }
        }
        return (text.length() + 3) / 4;
    }

    #! Validates the caller's automatic tool-repair policy before any provider request
    private static bool toolRepairEnabled(hash<auto> body) {
        if (!exists body.tool_repair_enabled) { return True; }
        if (body.tool_repair_enabled.typeCode() != NT_BOOLEAN) {
            throw "LLM-REQUEST-ERROR", "tool_repair_enabled must be a boolean";
        }
        return body.tool_repair_enabled;
    }

    #! Returns a boolean facade control of the request, validated before any provider request
    private static bool facadeFlag(hash<auto> body, string control, bool default_value) {
        if (!exists body{control}) { return default_value; }
        if (body{control}.typeCode() != NT_BOOLEAN) {
            throw "LLM-REQUEST-ERROR", sprintf("%s must be a boolean", control);
        }
        return body{control};
    }

    #! Parses an OpenAI-compatible request for provider-native dispatch
    private hash<auto> parseOpenAiChatCompletionsRequest(hash<auto> body, *hash<LlmFacadeCallOptions> call_opts) {
        hash<LlmRequestOptions> options_h = <LlmRequestOptions>{};
        if (body.hasKey("cancellation")) {
            if (!(body.cancellation instanceof LlmCancellation)) {
                throw "LLM-REQUEST-ERROR", "cancellation must be an LlmCancellation";
            }
            options_h.cancellation = body.cancellation;
            remove body.cancellation;
        }
        if (call_opts.cancellation) {
            # one call has one token: two different ones would leave one of them unable to stop it
            if (options_h.cancellation && options_h.cancellation !== call_opts.cancellation) {
                throw "LLM-REQUEST-ERROR", "cancellation is given in both the request body and the call options "
                    "with different tokens";
            }
            options_h.cancellation = call_opts.cancellation;
        }
        if (call_opts.telemetry_observer) {
            options_h.telemetry_observer = call_opts.telemetry_observer;
        }
        if (exists call_opts.telemetry_context) {
            options_h.telemetry_context = call_opts.telemetry_context;
        }
        if (call_opts.attempt_correlation_id.val()) {
            options_h.attempt_correlation_id = call_opts.attempt_correlation_id;
        }
        if (exists call_opts.attempt_cause) {
            options_h.attempt_cause = call_opts.attempt_cause;
        }
        if (call_opts.attempt_cause_reason.val()) {
            options_h.attempt_cause_reason = call_opts.attempt_cause_reason;
        }
        if (body.model.val()) {
            options_h.model = body.model;
        }
        if (exists body.max_output_tokens) {
            options_h.max_output_tokens = body.max_output_tokens;
        } else if (exists body.max_completion_tokens) {
            options_h.max_output_tokens = body.max_completion_tokens;
        } else if (exists body.max_tokens) {
            options_h.max_tokens = body.max_tokens;
        }
        if (exists body.reasoning_token_budget) {
            options_h.reasoning_token_budget = body.reasoning_token_budget;
        }
        if (exists body.reasoning_effort) {
            options_h.reasoning_effort = body.reasoning_effort;
        }
        if (exists body.temperature) {
            options_h.temperature = body.temperature;
        }
        if (exists body.timeout_ms) {
            options_h.timeout_ms = body.timeout_ms;
        }
        if (exists body.max_retries) {
            options_h.max_retries = body.max_retries;
        }
        if (exists body.rate_limit_retries) {
            options_h.rate_limit_retries = body.rate_limit_retries;
        }
        if (body.deadline.typeCode() == NT_DATE) {
            options_h.deadline = body.deadline;
        }
        if (body.cached_content.val()) {
            options_h.cached_content = body.cached_content;
        }

        hash<auto!> body_options;
        provider.applyOpenAiRequestControls(\body_options, body);
        if (body.generationConfig.typeCode() == NT_HASH) {
            body_options.generationConfig = body.generationConfig;
        }
        if (exists body.tool_choice) {
            provider.applyOpenAiToolChoice(\body_options, body.tool_choice);
        }
        *hash<auto> output_schema = getOpenAiResponseSchema(body);
        if (output_schema) {
            provider.applyOpenAiResponseFormat(\body_options, \options_h,
                output_schema, body.response_format);
        }
        if (body_options) {
            options_h.body_options = body_options;
        }

        return {
            "messages": openAiMessagesToChatMessages(body.messages ?? ()),
            "tools": openAiToolsToToolDefinitions(body.tools),
            "options": options_h,
        };
    }

    private static list<hash<ChatMessage>> openAiMessagesToChatMessages(
            list<auto> raw_messages) {
        list<hash<ChatMessage>> messages = ();
        foreach auto raw in (raw_messages) {
            if (raw.typeCode() != NT_HASH) {
                continue;
            }
            hash<auto> msg = cast<hash>(raw);
            hash<ChatMessage> out_h = <ChatMessage>{
                "role": msg.role ?? "user",
            };
            if (msg.content.typeCode() == NT_LIST) {
                list<hash<ContentPart>> parts = ();
                foreach auto raw_part in (msg.content) {
                    if (raw_part.typeCode() != NT_HASH) {
                        continue;
                    }
                    hash<auto> part = cast<hash>(raw_part);
                    if (part.type == "text" && part.text.val()) {
                        hash<ContentPart> cp = <ContentPart>{
                            "type": "text",
                            "text": part.text,
                        };
                        if (part.cache_control.typeCode() == NT_HASH) {
                            cp.cache_control = part.cache_control;
                        }
                        push parts, cp;
                    } else if (part.type == "thinking") {
                        if (!out_h.reasoning_blocks) {
                            out_h.reasoning_blocks = ();
                        }
                        push out_h.reasoning_blocks, part;
                    } else if (part.type == "image_url") {
                        *hash<ContentPart> cp =
                            dataUrlToContentPart(part.image_url.url, "image",
                                NOTHING);
                        if (cp) {
                            push parts, cp;
                        }
                    } else if (part.type == "file") {
                        *hash<ContentPart> cp =
                            dataUrlToContentPart(part."file".file_data,
                                "file", part."file".filename);
                        if (cp) {
                            push parts, cp;
                        }
                    }
                }
                if (parts) {
                    out_h.content_parts = parts;
                }
            } else if (msg.content.val()) {
                out_h.content = msg.content.toString();
            }

            if (msg.tool_calls) {
                list<hash<ChatToolCall>> tool_calls = ();
                foreach auto raw_tc in (msg.tool_calls) {
                    if (raw_tc.typeCode() != NT_HASH) {
                        continue;
                    }
                    hash<auto> tc = cast<hash>(raw_tc);
                    hash<ChatToolCall> tool_call = <ChatToolCall>{
                        "id": tc.id ?? tc.function.name ?? "tool-call",
                        "name": tc.function.name,
                        "arguments": parseOpenAiToolArguments(
                            tc.function.arguments),
                        "thought_signature":
                            tc.thought_signature.typeCode() == NT_STRING
                                ? tc.thought_signature
                                : NOTHING,
                    };
                    push tool_calls, tool_call;
                }
                if (tool_calls) {
                    out_h.tool_calls = tool_calls;
                }
            }
            if (msg.tool_call_id.val()) {
                out_h.tool_call_id = msg.tool_call_id;
            }
            if (msg.name.val()) {
                out_h.name = msg.name;
            }
            # provider reasoning blocks have to survive the round trip
            # through this neutral OpenAI-shaped format the same way the
            # Gemini reasoning signature does: an Anthropic thinking turn
            # replayed without its blocks is rejected, and the blocks are
            # only ever carried, never inspected.  Other providers ignore
            # the extra key.
            if (msg.reasoning_blocks.typeCode() == NT_LIST
                    && msg.reasoning_blocks) {
                out_h.reasoning_blocks = msg.reasoning_blocks;
            } else if (msg.reasoning_content.typeCode() == NT_STRING) {
                # DeepSeek requires this opaque channel on assistant history
                # for tool conversations, including an explicitly empty value.
                out_h.reasoning_blocks = ({"type": "deepseek_reasoning", "text": msg.reasoning_content},);
            }
            push messages, out_h;
        }
        return messages;
    }

    private static *list<hash<ToolDefinition>> openAiToolsToToolDefinitions(
            auto raw_tools) {
        if (raw_tools.typeCode() != NT_LIST || !raw_tools) {
            return NOTHING;
        }
        list<hash<ToolDefinition>> tools = ();
        foreach auto raw_tool in (raw_tools) {
            if (raw_tool.typeCode() != NT_HASH) {
                continue;
            }
            hash<auto> tool = cast<hash>(raw_tool);
            if (tool.type == "function" && tool.function.name.val()) {
                push tools, <ToolDefinition>{
                    "name": tool.function.name,
                    "description": tool.function.description,
                    "parameters": tool.function.parameters,
                    "strict": tool.function.strict,
                    "cache_control": tool.cache_control,
                };
            }
        }
        return tools ? tools : NOTHING;
    }

    private static *hash<ContentPart> dataUrlToContentPart(*string url,
            string part_type, *string filename) {
        if (!url.val()) {
            return NOTHING;
        }
        *list<*string> m = regex_extract(url,
            "^data:([^;]+);base64,(.*)$");
        if (!m || !m[0].val() || !m[1].val()) {
            return NOTHING;
        }
        try {
            hash<ContentPart> rv = <ContentPart>{
                "type": part_type,
                "mime_type": m[0],
                "data": parse_base64_string(m[1]),
            };
            if (filename.val()) {
                rv.filename = filename;
            }
            return rv;
        } catch () {
            return NOTHING;
        }
    }

    private static *hash<auto> parseOpenAiToolArguments(auto raw) {
        hash<LlmStructuredRepairResult> result =
            LlmStructuredRepair::parseJsonObject(raw);
        return result.valid ? cast<hash>(result.value) : {};
    }

    private static *hash<auto> getOpenAiResponseSchema(hash<auto> body) {
        if (body.response_format.typeCode() == NT_HASH
                && body.response_format.type == "json_schema"
                && body.response_format.json_schema.schema.typeCode()
                    == NT_HASH) {
            return body.response_format.json_schema.schema;
        }
        return NOTHING;
    }

    private static hash<auto> chatResponseToOpenAi(hash<ChatResponse> response,
            *string requested_model, *list<hash<ToolDefinition>> tools) {
        hash<auto!> message;
        message.role = "assistant";
        message.content = response.content;
        *list<hash<auto>> tool_calls;
        if (response.tool_calls) {
            tool_calls = ();
            foreach hash<ChatToolCall> tc in (response.tool_calls) {
                push tool_calls, chatToolCallToOpenAi(tc, tools);
            }
        }
        # emit provider reasoning blocks on the assistant message so a
        # caller that replays this turn through the OpenAI-shaped facade
        # sends them back; openAiMessagesToChatMessages() reads the key
        # back into ChatMessage::reasoning_blocks
        if (response.reasoning_blocks.typeCode() == NT_LIST
                && response.reasoning_blocks) {
            message.reasoning_blocks = response.reasoning_blocks;
        }
        *string open_ai_finish = responseHasProviderStopReason(response)
            ? genericStopReasonToOpenAi(response.stop_reason)
            : NOTHING;
        hash<auto> resolved = AbstractLlmProvider::resolveTerminalToolCalls(
            open_ai_finish, tool_calls, True);
        open_ai_finish = resolved.stop_reason;
        if (resolved.tool_calls) {
            message.tool_calls = resolved.tool_calls;
        }
        hash<auto!> rv = {
            "object": "chat.completion",
            "choices": ({
                "index": 0,
                "message": message,
                "finish_reason": open_ai_finish,
            },),
            "usage": response.usage,
        };
        if (response.id.val()) {
            rv.id = response.id;
        }
        *string model = response.model ?? requested_model;
        if (model.val()) {
            rv.model = model;
        }
        if (response.provider_diagnostics.typeCode() == NT_HASH) {
            rv.provider_diagnostics = response.provider_diagnostics;
        }
        if (response.raw.created.typeCode() == NT_INT) {
            rv.created = response.raw.created;
        }
        if (response.raw.service_tier.typeCode() == NT_STRING) {
            rv.service_tier = response.raw.service_tier;
        }
        return rv;
    }

    #! Attaches bounded tool-protocol diagnostics to an OpenAI-shaped response
    /** Records only closed request codes and structural counts.  Prompt text,
        generated content, function names, and function arguments are excluded
        so this metadata is safe for normal telemetry and error diagnostics.
    */
    private static hash<auto> attachOpenAiToolProtocolDiagnostics(
            hash<auto> response, hash<auto> request,
            *list<hash<ToolDefinition>> tools,
            hash<LlmRequestOptions> options, bool streaming) {
        hash<auto!> rv;
        rv += response;
        hash<auto!> provider_diagnostics;
        if (rv.provider_diagnostics.typeCode() == NT_HASH) {
            provider_diagnostics += cast<hash>(rv.provider_diagnostics);
        }

        hash<auto!> protocol = {
            "contract_version": "qore.llm.tool_protocol.v1",
            "request_tool_choice_code":
                openAiToolChoiceDiagnosticCode(request.tool_choice),
            "request_tool_count": tools ? tools.size() : 0,
            "streaming": streaming,
            "normalized_tool_call_count": openAiResponseToolCallCount(rv),
            "normalized_content_present":
                openAiResponseHasMessageContent(rv),
        };
        hash<auto> body_options = options.body_options.typeCode() == NT_HASH
            ? cast<hash>(options.body_options) : {};
        hash<auto> function_config =
            body_options.toolConfig.functionCallingConfig.typeCode() == NT_HASH
                ? cast<hash>(body_options.toolConfig.functionCallingConfig)
                : {};
        if (function_config.mode.typeCode() == NT_STRING
                && function_config.mode.val()) {
            protocol.native_function_calling_mode = function_config.mode;
        }
        if (function_config.allowedFunctionNames.typeCode() == NT_LIST) {
            protocol.native_allowed_function_count =
                function_config.allowedFunctionNames.size();
        }
        *string finish_reason =
            getOpenAiResponseFirstChoiceFinishReason(rv);
        if (finish_reason.val()) {
            protocol.normalized_finish_reason = finish_reason;
        }
        provider_diagnostics.tool_protocol = protocol;
        rv.provider_diagnostics = provider_diagnostics;
        return rv;
    }

    #! Returns a closed diagnostic code for an OpenAI tool-choice value
    private static string openAiToolChoiceDiagnosticCode(auto choice) {
        if (!exists choice) {
            return "absent";
        }
        if (choice.typeCode() == NT_STRING) {
            switch (choice.toString()) {
                case "none":
                case "auto":
                case "required":
                    return choice.toString();
                default:
                    return "other_string";
            }
        }
        if (choice.typeCode() == NT_HASH && choice.function.name.val()) {
            return "forced_function";
        }
        return "other_shape";
    }

    #! Returns the normalized tool-call count in an OpenAI response
    private static int openAiResponseToolCallCount(hash<auto> response) {
        if (response.choices.typeCode() != NT_LIST || !response.choices) {
            return 0;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        return choice.message.tool_calls.typeCode() == NT_LIST
            ? choice.message.tool_calls.size() : 0;
    }

    private static hash<auto> chatToolCallToOpenAi(hash<ChatToolCall> tc,
            *list<hash<ToolDefinition>> tools) {
        hash<auto> args = coerceToolArguments(tc.name, tc.arguments ?? {},
            tools);
        hash<auto!> rv = {
            "id": tc.id,
            "type": "function",
            "function": {
                "name": tc.name,
                "arguments": make_json(args),
            },
        };
        # the OpenAI tool-call shape is this backend's neutral conversation format, so a provider
        # reasoning signature has to survive the round trip through it: a Gemini call replayed
        # without its signature is rejected outright.  OpenAI-family providers ignore the extra key.
        if (tc.thought_signature.val()) {
            rv.thought_signature = tc.thought_signature;
        }
        return rv;
    }

    private static *string getForcedOpenAiToolName(hash<auto> body,
            *list<hash<ToolDefinition>> tools) {
        if (!exists body.tool_choice) {
            return NOTHING;
        }
        auto choice = body.tool_choice;
        if (choice.typeCode() == NT_HASH && choice.function.name.val()) {
            return choice.function.name;
        }
        if (choice.typeCode() == NT_STRING && choice == "required"
                && tools && tools.size() == 1) {
            return tools[0].name;
        }
        return NOTHING;
    }

    #! Returns True if the provider reported that it ended the response normally
    /** This is the one decision, made from the reason that the provider reported, whether text may be turned into a
        call of the forced tool and whether a response without output is repaired.  It is made before the response is
        converted to the OpenAI vocabulary, which has the same \c "stop" for a normal end and for a stop sequence,
        and it goes with the response from there; it must not be made again from a converted \c finish_reason
        (qore#9675).
    */
    private static bool endedNormally(hash<ChatResponse> response) {
        return responseHasProviderStopReason(response)
            && AbstractLlmProvider::isNormalEndStopReason(response.stop_reason);
    }

    #! The same decision as endedNormally() for an accumulated stream
    /** The state still has the reason of a stop sequence; only the chunks and the response made from it do not.
    */
    private static bool streamEndedNormally(hash<auto> state) {
        return AbstractLlmProvider::isNormalEndStopReason(state.finish_reason);
    }

    #! Makes a call of the forced tool from a response that has the arguments as JSON text
    /** Only for a response with \a normal_end (see endedNormally()): parseable text does not make an omitted,
        interrupted, filtered, paused, or unrecognized response complete, nor one cut at a stop sequence.
    */
    private static hash<auto> synthesizeOpenAiForcedToolCall(
            hash<auto> response, bool normal_end, *string forced_tool_name,
            *list<hash<ToolDefinition>> tools) {
        if (!normal_end || !forced_tool_name.val()
                || response.choices.typeCode() != NT_LIST
                || !response.choices) {
            return response;
        }
        list<auto> choices = cast<list>(response.choices);
        if (choices[0].typeCode() != NT_HASH) {
            return response;
        }
        hash<auto> choice = cast<hash>(choices[0]);
        if (choice.message.typeCode() != NT_HASH) {
            return response;
        }
        hash<auto> message = cast<hash>(choice.message);
        if (message.tool_calls) {
            return response;
        }
        *hash<auto> args = parseOpenAiForcedToolContent(message.content);
        if (!args) {
            return response;
        }
        args = coerceToolArguments(forced_tool_name, args, tools);

        hash<auto!> new_message;
        new_message += message;
        new_message.tool_calls = ({
            "id": "forced_tool_call_1",
            "type": "function",
            "function": {
                "name": forced_tool_name,
                "arguments": make_json(args),
            },
        },);

        hash<auto!> new_choice;
        new_choice += choice;
        new_choice.message = new_message;
        new_choice.finish_reason = "tool_calls";
        choices[0] = new_choice;

        hash<auto!> rv;
        rv += response;
        rv.choices = choices;
        return rv;
    }

    private *hash<auto> retryForcedToolAsJson(
            list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools,
            hash<LlmRequestOptions> options, *string forced_tool_name,
            string failure_description, *LlmAttemptTracker attempt_tracker,
            string cause_reason = "malformed_function_call") {
        *hash<auto> retry = prepareForcedToolJsonRetry(messages, tools, options, forced_tool_name,
            failure_description);
        if (!retry) {
            return NOTHING;
        }

        if (attempt_tracker) {
            attempt_tracker.setNextCause(LlmAttemptCause::Fallback, cause_reason, "chat");
        }
        hash<ChatResponse> retry_response;
        try {
            retry_response = chat(retry.messages, NOTHING,
                withAttemptTracker(cast<hash<LlmRequestOptions>>(retry.options), attempt_tracker));
        } catch (hash<ExceptionInfo> ex) {
            if (!ForcedToolJsonRetryUnsatisfiedErrors{ex.err}) {
                rethrow;
            }
            # An unsatisfied repair is information, not a failure: report it as
            # "no repair" so every caller can fall through to the repair that a
            # native-tool-calling provider can actually answer.
            return NOTHING;
        }
        return finishForcedToolJsonRetry(retry_response, retry.options, tools, forced_tool_name);
    }

    #! Returns the messages and options of a forced-tool JSON repair, or nothing if the forced tool cannot be repaired
    private *hash<auto> prepareForcedToolJsonRetry(list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools, hash<LlmRequestOptions> options, *string forced_tool_name,
            string failure_description) {
        if (!forced_tool_name.val()) {
            return NOTHING;
        }
        *hash<ToolDefinition> forced_tool = findToolDefinition(tools,
            forced_tool_name);
        if (!forced_tool || forced_tool.parameters.typeCode() != NT_HASH) {
            return NOTHING;
        }

        list<hash<ChatMessage>> retry_messages = messages;
        push retry_messages, <ChatMessage>{
            "role": "system",
            "content": failure_description + " Return only a JSON object "
                "matching the requested function arguments schema; do not "
                "call a tool.",
        };

        hash<LlmRequestOptions> retry_options =
            makeForcedToolJsonRetryOptions(options, forced_tool.parameters);
        return {
            "messages": retry_messages,
            "options": retry_options,
        };
    }

    #! Returns the OpenAI-compatible response of a forced-tool JSON repair
    private hash<auto> finishForcedToolJsonRetry(hash<ChatResponse> retry_response,
            hash<LlmRequestOptions> retry_options, *list<hash<ToolDefinition>> tools, string forced_tool_name) {
        return synthesizeOpenAiForcedToolCall(chatResponseToOpenAi(
            retry_response, retry_options.model ?? provider.getModel(), tools),
            endedNormally(retry_response), forced_tool_name, tools);
    }

    private *hash<auto> retryRequiredToolNoOutput(
            list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools,
            hash<LlmRequestOptions> options, *string forced_tool_name,
            hash<auto> original_response, *LlmAttemptTracker attempt_tracker) {
        if (!tools) {
            return NOTHING;
        }
        if (forced_tool_name.val()) {
            *hash<auto> retry = retryForcedToolAsJson(messages, tools,
                options, forced_tool_name, RequiredToolNoOutputDescription,
                attempt_tracker, "required_tool_no_output");
            if (retry && openAiResponseHasToolCall(retry)) {
                return attachForcedToolRetryDiagnostics(retry,
                    original_response, retry, True, True,
                    "required_tool_no_output");
            }
            # The JSON repair asks for raw arguments with NO tools attached, so
            # a provider that can only answer with native tool calls has no way
            # to satisfy it and replies with ordinary prose.  Abandoning the
            # turn here left such a provider permanently unrepairable: the
            # caller received the original empty completion, executed no tool,
            # and reported a model that simply declined to act.
            #
            # Fall through to the structural retry below instead, which resends
            # the tools.  That is the repair a native-tool-calling provider can
            # actually answer, and it costs one extra request only in the case
            # that was previously guaranteed to fail.
        }
        if (attempt_tracker) {
            attempt_tracker.setNextCause(LlmAttemptCause::Fallback, "required_tool_no_output", "chat");
        }
        hash<ChatResponse> retry_response = chat(getRequiredToolRetryMessages(messages), tools,
            withAttemptTracker(options, attempt_tracker));
        return finishRequiredToolRetry(retry_response, options, tools, forced_tool_name, original_response);
    }

    #! Returns the messages of a structural repair of a response without the required tool call
    private static list<hash<ChatMessage>> getRequiredToolRetryMessages(list<hash<ChatMessage>> messages) {
        list<hash<ChatMessage>> retry_messages = messages;
        push retry_messages, <ChatMessage>{
            "role": "system",
            "content": "The previous response returned no content and no "
                "function call even though a tool call was required. Call "
                "exactly one available function now and provide valid JSON "
                "arguments for that function.",
        };
        return retry_messages;
    }

    #! Returns the OpenAI-compatible response of a structural repair, with its diagnostics
    private hash<auto> finishRequiredToolRetry(hash<ChatResponse> retry_response, hash<LlmRequestOptions> options,
            *list<hash<ToolDefinition>> tools, *string forced_tool_name, hash<auto> original_response) {
        hash<auto> retry = synthesizeOpenAiForcedToolCall(chatResponseToOpenAi(
            retry_response, options.model ?? provider.getModel(), tools),
            endedNormally(retry_response), forced_tool_name, tools);
        return attachForcedToolRetryDiagnostics(retry, original_response,
            retry, True, openAiResponseHasToolCall(retry),
            "required_tool_no_output");
    }

    private static *hash<ToolDefinition> findToolDefinition(
            *list<hash<ToolDefinition>> tools, string name) {
        if (!tools) {
            return NOTHING;
        }
        foreach hash<ToolDefinition> tool in (tools) {
            if (tool.name == name) {
                return tool;
            }
        }
        return NOTHING;
    }

    private static hash<auto> coerceToolArguments(string tool_name,
            hash<auto> args, *list<hash<ToolDefinition>> tools) {
        *hash<ToolDefinition> tool = findToolDefinition(tools, tool_name);
        if (!tool || tool.parameters.typeCode() != NT_HASH) {
            return args;
        }
        hash<LlmStructuredRepairResult> result =
            LlmStructuredRepair::coerceBySchema(args, tool.parameters);
        return result.valid ? cast<hash>(result.value) : args;
    }

    private hash<LlmRequestOptions> makeForcedToolJsonRetryOptions(
            hash<LlmRequestOptions> options, hash<auto> output_schema) {
        hash<LlmRequestOptions> retry_options = <LlmRequestOptions>{};
        # the repair is part of the call: it keeps the call's deadline, timeout, retry budgets and cancellation
        foreach string key in (("model", "temperature",
                "telemetry_observer", "telemetry_context", "deadline", "timeout_ms", "max_retries",
                "rate_limit_retries", "cancellation")) {
            if (exists options{key}
                    && options{key}.typeCode() != NT_NOTHING) {
                retry_options{key} = options{key};
            }
        }
        int resolved_output_tokens =
            provider.getRequestMaxOutputTokens(options);
        retry_options.max_output_tokens = resolved_output_tokens
            < ForcedToolJsonRetryMinOutputTokens
            ? ForcedToolJsonRetryMinOutputTokens : resolved_output_tokens;
        # This retry only has to produce one schema-constrained JSON object.
        # Hidden reasoning competes with the visible JSON for the same output
        # budget on Gemini-family providers and can otherwise consume it all.
        retry_options.reasoning_token_budget = 0;
        retry_options.output_schema = output_schema;
        *hash<auto> retry_body_options = stripForcedToolBodyOptions(
            options.body_options);
        if (retry_body_options) {
            retry_options.body_options = retry_body_options;
        }
        return retry_options;
    }

    private static *hash<auto> stripForcedToolBodyOptions(
            *hash<auto> body_options) {
        if (!body_options) {
            return NOTHING;
        }
        hash<auto!> rv;
        rv += body_options;
        remove rv.tool_choice;
        remove rv.toolConfig;
        if (rv.generationConfig.typeCode() == NT_HASH) {
            hash<auto!> generation_config;
            generation_config += cast<hash>(rv.generationConfig);
            remove generation_config.maxOutputTokens;
            remove generation_config.thinkingConfig;
            remove generation_config.responseMimeType;
            remove generation_config.responseSchema;
            if (generation_config) {
                rv.generationConfig = generation_config;
            } else {
                remove rv.generationConfig;
            }
        }
        return rv ? rv : NOTHING;
    }

    private static bool shouldRetryForcedToolAsJson(hash<auto> response,
            *string forced_tool_name) {
        if (!forced_tool_name.val() || openAiResponseHasToolCall(response)
                || response.choices.typeCode() != NT_LIST
                || !response.choices) {
            return False;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        string finish_reason = choice.finish_reason ?? "";
        return finish_reason.upr() == "MALFORMED_FUNCTION_CALL";
    }

    #! Returns True if a response without the required tool call and without text is to be repaired
    /** \a normal_end is the decision of endedNormally() or streamEndedNormally() for \a response
    */
    private static bool shouldRetryRequiredToolNoOutput(hash<auto> response,
            bool normal_end, hash<auto> request, *list<hash<ToolDefinition>> tools) {
        if (!isOpenAiToolChoiceRequired(request.tool_choice)
                || !tools
                || openAiResponseHasToolCall(response)
                || response.provider_diagnostics.forced_tool_retry.attempted
                || response.choices.typeCode() != NT_LIST
                || !response.choices) {
            return False;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        hash<auto> message = choice.message.typeCode() == NT_HASH
            ? cast<hash>(choice.message) : {};
        if (message.content.val()) {
            return False;
        }
        string finish_reason = (choice.finish_reason ?? "").toString();
        if (finish_reason == "content_filter"
                || finish_reason == "length") {
            return False;
        }
        hash<auto> usage = response.usage.typeCode() == NT_HASH
            ? cast<hash>(response.usage) : {};
        # Cohere reports its counts in "tokens"; a count that is not read looks like a response without output, and
        # a response whose call was dropped for its stop reason was asked for again
        int output_tokens = (usage.completion_tokens
            ?? usage.output_tokens ?? usage.tokens.output_tokens ?? 0).toInt();
        return output_tokens == 0 || normal_end
            || finish_reason.upr() == "MALFORMED_FUNCTION_CALL"
            || !finish_reason.val();
    }

    private static bool isOpenAiToolChoiceRequired(auto choice) {
        if (!exists choice) {
            return False;
        }
        return choice == "required"
            || (choice.typeCode() == NT_HASH
                && choice.function.name.val());
    }

    private static bool openAiResponseHasToolCall(hash<auto> response) {
        if (response.choices.typeCode() != NT_LIST || !response.choices) {
            return False;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        return choice.message.tool_calls.typeCode() == NT_LIST
            && choice.message.tool_calls.size() > 0;
    }

    private static bool openAiResponseHasMessageContent(
            hash<auto> response) {
        if (response.choices.typeCode() != NT_LIST || !response.choices) {
            return False;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        hash<auto> message = choice.message.typeCode() == NT_HASH
            ? cast<hash>(choice.message) : {};
        return message.content.val();
    }

    private static hash<auto> attachForcedToolRetryDiagnostics(
            hash<auto> response, hash<auto> original_response,
            hash<auto> retry_response, bool returned_retry_response,
            bool recovered_tool_call, string reason) {
        hash<auto!> rv;
        rv += response;

        hash<auto!> diagnostics = {};
        if (rv.provider_diagnostics.typeCode() == NT_HASH) {
            diagnostics += cast<hash>(rv.provider_diagnostics);
        }

        hash<auto!> retry_diagnostics = {
            "attempted": True,
            "reason": reason,
            "returned_retry_response": returned_retry_response,
            "recovered_tool_call": recovered_tool_call,
        };

        *string original_finish =
            getOpenAiResponseFirstChoiceFinishReason(original_response);
        if (original_finish.val()) {
            retry_diagnostics.original_finish_reason = original_finish;
        }
        *string retry_finish =
            getOpenAiResponseFirstChoiceFinishReason(retry_response);
        if (retry_finish.val()) {
            retry_diagnostics.retry_finish_reason = retry_finish;
        }
        if (original_response.provider_diagnostics.typeCode() == NT_HASH) {
            retry_diagnostics.original_provider_diagnostics =
                original_response.provider_diagnostics;
        }
        if (retry_response.provider_diagnostics.typeCode() == NT_HASH) {
            retry_diagnostics.retry_provider_diagnostics =
                retry_response.provider_diagnostics;
        }

        diagnostics.forced_tool_retry = retry_diagnostics;
        rv.provider_diagnostics = diagnostics;
        return rv;
    }

    private static *string getOpenAiResponseFirstChoiceFinishReason(
            hash<auto> response) {
        if (response.choices.typeCode() != NT_LIST || !response.choices) {
            return NOTHING;
        }
        hash<auto> choice = cast<hash>(
            cast<list>(response.choices)[0]);
        string finish_reason = (choice.finish_reason ?? "").toString();
        return finish_reason.val() ? finish_reason : NOTHING;
    }

    private static *hash<auto> parseOpenAiForcedToolContent(*string content) {
        if (!content.val()) {
            return NOTHING;
        }
        hash<LlmStructuredRepairResult> result =
            LlmStructuredRepair::parseJsonObject(content);
        return result.valid ? cast<hash>(result.value) : NOTHING;
    }

    #! Returns True if the provider's raw response supplied a stop/finish reason (or refusal/block)
    private static bool responseHasProviderStopReason(hash<ChatResponse> response) {
        if (response.tool_calls) {
            return True;
        }
        if (response.raw.typeCode() != NT_HASH) {
            return response.stop_reason.val();
        }
        hash<auto> raw = response.raw;
        if (raw.choices.typeCode() == NT_LIST && raw.choices && raw.choices[0].typeCode() == NT_HASH) {
            hash<auto> c0 = raw.choices[0];
            if (c0.finish_reason.val()) {
                return True;
            }
            if (c0.message.typeCode() == NT_HASH && c0.message.refusal.val()) {
                return True;
            }
            return False;
        }
        if (raw.type == "message") {
            return raw.stop_reason.val();
        }
        if (raw.output.typeCode() == NT_HASH) {
            return raw.stopReason.val();
        }
        if (raw.candidates.typeCode() == NT_LIST || raw.promptFeedback.typeCode() == NT_HASH) {
            return (raw.candidates.typeCode() == NT_LIST && raw.candidates
                    && raw.candidates[0].typeCode() == NT_HASH && raw.candidates[0].finishReason.val())
                || (raw.promptFeedback.typeCode() == NT_HASH && raw.promptFeedback.blockReason.val());
        }
        # Cohere v2 native chat response shape
        if (raw.message.typeCode() == NT_HASH) {
            return raw.finish_reason.val();
        }
        if (raw.hasKey("stop_reason")) {
            return raw.stop_reason.val();
        }
        return response.stop_reason.val();
    }

    private static *string genericStopReasonToOpenAi(*string reason) {
        if (!reason.val()) {
            return NOTHING;
        }
        switch (reason) {
            case "tool_use":
                return "tool_calls";
            case "max_tokens":
                return "length";
            case "content_filter":
                return "content_filter";
            case "stop_sequence":
            case "end_turn":
                return "stop";
            default:
                return reason;
        }
    }

    #! Returns the state of a new stream
    /** @param model the model of the request
        @param structured_output True if the request has an output schema; see
        @ref AbstractLlmProvider::updateOpenAiStreamStateFromRaw()
    */
    private static hash<auto> newOpenAiStreamState(*string model, bool structured_output = False) {
        return {
            "id": NOTHING,
            "model": model,
            "content": "",
            "tool_calls": (),
            "finish_reason": NOTHING,
            "usage": NOTHING,
            "provider_diagnostics": NOTHING,
            "structured_output": structured_output,
        };
    }

    #! Updates an OpenAI-compatible stream state from a stream event through the provider hooks
    /** @param state the stream state to update in place
        @param event the event received from the provider

        @return the OpenAI-shaped tool-call deltas in the event
    */
    private list<hash<auto>> updateStreamState(reference<hash<auto>> state,
            hash<ChatStreamEvent> event) {
        if (event.raw) {
            if (event.raw.created.typeCode() == NT_INT) {
                state.created = event.raw.created;
            }
            provider.updateOpenAiStreamStateFromRaw(\state, event.raw);
        }
        list<hash<auto>> streamed = provider.getOpenAiToolCallDeltas(\state,
            event.raw);
        if (event.done) {
            hash<auto> resolved = AbstractLlmProvider::resolveTerminalToolCalls(
                state.finish_reason, state.tool_calls, True);
            state.finish_reason = resolved.stop_reason;
            state.tool_calls = resolved.tool_calls ?? ();
            if (!resolved.tool_calls) {
                streamed = ();
            }
        }
        return streamed;
    }

    private *hash<auto> chatStreamEventToOpenAiChunk(
            reference<hash<auto>> state, hash<ChatStreamEvent> event) {
        list<hash<auto>> streamed = updateStreamState(\state, event);
        if (event.raw.service_tier.typeCode() == NT_STRING) {
            state.service_tier = event.raw.service_tier;
        }
        hash<auto!> delta;
        # the final event can carry the last text chunk (for example an OpenAI chunk with both content and a
        # finish_reason, or a Gemini chunk with both text and a finishReason)
        if (event.delta.val()) {
            state.content += event.delta;
            delta.content = event.delta;
        }
        if (streamed) {
            delta.tool_calls = streamed;
        }
        if (event.done) {
            # Do not invent "stop" when the provider omitted a finish_reason (qore#9675);
            # normalize "stop_sequence" -> "stop" only after resolveTerminalToolCalls() has run
            *string chunk_finish = state.finish_reason == "stop_sequence" ? "stop" : state.finish_reason;
            return makeOpenAiStreamChunk(state, delta, chunk_finish);
        }
        if (!delta) {
            return NOTHING;
        }
        return makeOpenAiStreamChunk(state, delta, NOTHING);
    }

    private static hash<auto> makeOpenAiStreamChunk(hash<auto> state,
            *hash<auto> delta, *string finish_reason) {
        hash<auto!> rv = {
            "object": "chat.completion.chunk",
            "choices": ({
                "index": 0,
                "delta": delta ?? {},
                "finish_reason": finish_reason,
            },),
        };
        if (state.id.val()) {
            rv.id = state.id;
        }
        if (state.model.val()) {
            rv.model = state.model;
        }
        if (state.usage) {
            rv.usage = state.usage;
        }
        if (state.created.typeCode() == NT_INT) {
            rv.created = state.created;
        }
        if (state.service_tier.typeCode() == NT_STRING) {
            rv.service_tier = state.service_tier;
        }
        if (finish_reason.val() && state.reasoning_blocks) {
            rv.reasoning_blocks = state.reasoning_blocks;
        }
        # Terminal chunks carry provider diagnostics; callback gateways
        # otherwise cannot return final metadata through their streaming
        # callback's nothing return type.  Telemetry consumers must apply
        # their own fixed-field allowlist before recording these values.
        if (finish_reason.val()
                && state.provider_diagnostics.typeCode() == NT_HASH) {
            rv.provider_diagnostics = state.provider_diagnostics;
        }
        return rv;
    }

    #! Converts an accumulated OpenAI-compatible stream state to a ChatResponse
    private static hash<ChatResponse> streamStateToChatResponse(hash<auto> state,
            *hash<auto> last_raw) {
        list<hash<ChatToolCall>> tool_calls = ();
        foreach auto raw_call in (state.tool_calls) {
            if (raw_call.typeCode() != NT_HASH) {
                continue;
            }
            hash<auto> tc = cast<hash>(raw_call);
            hash<ChatToolCall> call = <ChatToolCall>{
                "id": tc.id.val() ? tc.id.toString() : sprintf("tc_%d", $#),
                "name": tc."function".name.val() ? tc."function".name.toString() : "",
                "arguments": parseStreamedToolArguments(tc."function".arguments),
            };
            if (tc.thought_signature.typeCode() == NT_STRING
                    && tc.thought_signature.val()) {
                call.thought_signature = tc.thought_signature;
            }
            push tool_calls, call;
        }
        *string stop_reason;
        switch (state.finish_reason) {
            case "stop":
                stop_reason = "end_turn";
                break;
            case "tool_calls":
                stop_reason = "tool_use";
                break;
            case "length":
            case "model_length":
                stop_reason = "max_tokens";
                break;
            case "content_filter":
                stop_reason = "content_filter";
                break;
            default:
                stop_reason = state.finish_reason;
        }
        hash<auto> resolved = AbstractLlmProvider::resolveTerminalToolCalls(
            stop_reason, tool_calls);
        hash<ChatResponse> rv = <ChatResponse>{
            "id": state.id,
            "model": state.model,
            "stop_reason": resolved.stop_reason ?? "end_turn",
            "content": state.content.val() ? state.content : NOTHING,
            "tool_calls": resolved.tool_calls,
            "usage": state.usage.typeCode() == NT_HASH ? cast<hash>(state.usage) : {},
            "raw": last_raw,
        };
        if (state.provider_diagnostics.typeCode() == NT_HASH) {
            rv.provider_diagnostics = state.provider_diagnostics;
        }
        if (state.reasoning_blocks.typeCode() == NT_LIST && state.reasoning_blocks) {
            rv.reasoning_blocks = state.reasoning_blocks;
        }
        return rv;
    }

    #! Parses streamed tool-call arguments
    /** @return the arguments as a hash; arguments that are not a JSON object
        are returned in the \c _raw key so they remain visible
    */
    private static *hash<auto> parseStreamedToolArguments(auto arguments) {
        switch (arguments.typeCode()) {
            case NT_HASH:
                return cast<hash>(arguments);
            case NT_STRING:
                break;
            default:
                return NOTHING;
        }
        string text = arguments;
        if (!text.val()) {
            return NOTHING;
        }
        hash<LlmStructuredRepairResult> result =
            LlmStructuredRepair::parseJsonObject(text);
        return result.valid ? cast<hash>(result.value) : {"_raw": text};
    }

    private static hash<auto> streamStateToOpenAiResponse(hash<auto> state) {
        hash<auto> resolved = AbstractLlmProvider::resolveTerminalToolCalls(
            state.finish_reason, state.tool_calls, True);
        hash<auto!> message = {
            "role": "assistant",
            "content": state.content.val() ? state.content : NOTHING,
        };
        if (resolved.tool_calls) {
            message.tool_calls = resolved.tool_calls;
        }
        if (state.reasoning_blocks) {
            message.reasoning_blocks = state.reasoning_blocks;
        }
        *string open_ai_finish = resolved.stop_reason == "stop_sequence" ? "stop" : resolved.stop_reason;
        hash<auto!> rv = {
            "object": "chat.completion",
            "choices": ({
                "index": 0,
                "message": message,
                "finish_reason": open_ai_finish,
            },),
            "usage": state.usage ?? {},
        };
        if (state.id.val()) {
            rv.id = state.id;
        }
        if (state.model.val()) {
            rv.model = state.model;
        }
        if (state.provider_diagnostics.typeCode() == NT_HASH) {
            rv.provider_diagnostics = state.provider_diagnostics;
        }
        if (state.created.typeCode() == NT_INT) {
            rv.created = state.created;
        }
        if (state.service_tier.typeCode() == NT_STRING) {
            rv.service_tier = state.service_tier;
        }
        return rv;
    }
}

} # namespace QoreLlmUtils
