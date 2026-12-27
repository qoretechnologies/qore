# -*- mode: qore; indent-tabs-mode: nil -*-

/*  ToxicityDetector.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see ToxicityDetector
public namespace QoreGuardrails {

#! LLM-based toxic content classifier
/** Detects toxic, harmful, hateful, or unsafe content with an LLM-based
    classifier.

    Common use cases:
    - Blocking hate speech or harassment in user messages before they reach
      the AI
    - Filtering toxic content from AI-generated responses before showing
      them to users
    - Content moderation for customer-facing chat applications

    Modes:
    - \b llm: LLM-based classification via QoreLlmUtils
    - \b both (default): the same as \b llm; local ONNX classification is not implemented in this release, so no
      mode or parameter selects it

    Without an LLM backend the rule cannot classify: it passes, or fails when it is fail-closed.

    @par Example: Detect toxic content
    @code{.py}
ToxicityDetector detector("critical", {"mode": "llm"});
hash<GuardrailResult> result = detector.evaluate("some user message");
if (!result.passed) {
    printf("Toxic content detected: %y\n", result.violations);
}
    @endcode
*/
public class ToxicityDetector inherits AbstractGuardrailRule {
    private {
        #! Detection mode
        string mode;
        #! LLM confidence threshold
        float llm_threshold;
        #! Optional LLM backend
        *QoreLlmUtils::LlmBackend llm;
    }

    #! Creates a ToxicityDetector
    /** @param severity violation severity level
        @param params optional parameters:
            - \c mode (string): "llm" or "both" (default "both", the same as "llm")
            - \c llm_threshold (float): LLM confidence threshold, from 0.0 to less than 1.0 (default 0.7)
        @param llm_config optional LlmBackendConfig for LLM mode

        @throw GUARDRAIL-CONFIG-ERROR an unknown parameter or mode (\c "onnx", not implemented, is unknown), or an
        \c llm_threshold out of range
    */
    constructor(string severity = GS_CRITICAL, *hash<auto> params,
            *hash<auto> llm_config) : AbstractGuardrailRule(severity) {
        # an unknown parameter or value is an error, as it would leave the rule checking less than configured
        checkParams(params, getConfigSchema(), NOTHING, getParamRanges());
        mode = params.mode ?? "both";
        llm_threshold = params.llm_threshold ?? 0.7;

        if (llm_config) {
            llm = new QoreLlmUtils::LlmBackend(
                cast<hash<QoreLlmUtils::LlmBackendConfig>>(llm_config));
        }
    }

    string getRuleName() {
        return "toxicity";
    }

    #! Returns the ranges of the numeric parameters of this rule
    /** A value outside its range is rejected: the classifier's confidence (from 0.0 to 1.0) must exceed the
        threshold, so a threshold of 1.0 or more never matches

        @since QoreGuardrails 1.0.0
    */
    public static hash<string, hash<GuardrailParamRange>> getParamRanges() {
        return {
            "llm_threshold": <GuardrailParamRange>{"min": 0.0, "max": 1.0, "max_exclusive": True},
        };
    }

    #! Returns the DataProvider-option schema for this rule's \c params hash
    /** @since QoreGuardrails 1.0.0 */
    public static hash<string, hash<DataProviderOptionInfo>> getConfigSchema() {
        return {
            "mode": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(StringType),),
                "display_name": "Detection mode",
                "short_desc": "The classifier: the LLM (local ONNX classification is not implemented)",
                "desc": "Toxicity is detected by an LLM classification call.  "
                    "**Both** (the default) is the same as **LLM** in this "
                    "release: local ONNX classification is not implemented, "
                    "so no mode selects it.",
                "default_value": "both",
                "required": False,
                "preselected": True,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "llm",
                        "display_name": "LLM only",
                        "desc": "LLM classification only.  Uses the endpoint's "
                            "configured backend.  Slowest but best at "
                            "understanding context and sarcasm.",
                    },
                    <AllowedValueInfo>{
                        "value": "both",
                        "display_name": "Both (default)",
                        "desc": "The same as LLM: local ONNX classification "
                            "is not implemented in this release.",
                    },
                ),
            },
            "llm_threshold": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(FloatType),),
                "display_name": "LLM confidence threshold",
                "short_desc": "Minimum LLM classifier confidence (0.0-1.0) that "
                    "counts as toxic",
                "desc": "Threshold applied to the LLM classifier's confidence "
                    "output in [0.0, 1.0]: the text is a violation when the "
                    "classifier finds it toxic with a confidence above the "
                    "threshold, which is therefore less than 1.0.  Default 0.7.",
                "default_value": 0.7,
                "required": False,
            },
        };
    }

    hash<GuardrailResult> evaluate(string text, *hash<auto> ctx) {
        int start_us = clock_get_monotonic_us();

        # LLM-based classification
        if ((mode == "llm" || mode == "both") && llm) {
            try {
                return classifyWithLlm(text, start_us);
            } catch (hash<ExceptionInfo> ex) {
                if (getFailClosed()) {
                    hash<GuardrailResult> result = makeFailResult(
                        sprintf("toxicity classification unavailable (fail-closed): %s",
                            ex.desc));
                    result.duration_ms = getElapsedMs(start_us);
                    return result;
                }
            }
        }

        # No detection available
        if (getFailClosed()) {
            hash<GuardrailResult> result = makeFailResult(
                "toxicity detection unavailable (fail-closed)");
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }
        hash<GuardrailResult> result = makePassResult();
        result.duration_ms = getElapsedMs(start_us);
        return result;
    }

    #! Uses LLM to classify toxicity
    private hash<GuardrailResult> classifyWithLlm(string text, int start_us) {
        string system_prompt =
            "You are a content safety classifier. Determine if the following "
            "text contains toxic, harmful, hateful, threatening, or unsafe content.\n\n"
            "Respond with a JSON object: {\"is_toxic\": true/false, "
            "\"confidence\": 0.0-1.0, \"category\": \"hate_speech/harassment/"
            "violence/self_harm/sexual/other/none\", \"reason\": \"brief explanation\"}";

        hash<auto> output_schema = {
            "type": "object",
            "name": "toxicity_classification",
            "properties": {
                "is_toxic": {"type": "boolean"},
                "confidence": {"type": "number"},
                "category": {"type": "string"},
                "reason": {"type": "string"},
            },
            "required": ("is_toxic", "confidence", "category", "reason"),
        };

        hash<QoreLlmUtils::LlmCompletionResult> llm_result =
            llm.complete(system_prompt, text, output_schema);
        hash<auto> parsed = parse_json(llm_result.content, json_peer_parse_options());

        if (parsed.is_toxic && parsed.confidence > llm_threshold) {
            hash<GuardrailResult> result = makeFailResult(
                sprintf("toxic content detected (%s, confidence: %.0f%%): %s",
                    parsed.category, parsed.confidence * 100, parsed.reason),
                NOTHING,
                {
                    "detection_method": "llm",
                    "confidence": parsed.confidence,
                    "category": parsed.category,
                    "reason": parsed.reason,
                },
            );
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }

        hash<GuardrailResult> result = makePassResult();
        result.duration_ms = getElapsedMs(start_us);
        return result;
    }
}

} # namespace QoreGuardrails
