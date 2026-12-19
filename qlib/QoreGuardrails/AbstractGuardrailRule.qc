# -*- mode: qore; indent-tabs-mode: nil -*-

/*  AbstractGuardrailRule.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see AbstractGuardrailRule
public namespace QoreGuardrails {

#! Severity levels for guardrail violations
public const GS_WARNING = "warning";
public const GS_HIGH = "high";
public const GS_CRITICAL = "critical";

#! Rule direction — when the rule should be evaluated
public const GD_INPUT = "input";
public const GD_OUTPUT = "output";
public const GD_BOTH = "both";

#! The valid severities of rules and violations
/** @since QoreGuardrails 1.0.0
*/
public const GuardrailSeverities = (GS_WARNING, GS_HIGH, GS_CRITICAL);

#! The valid rule directions
/** @since QoreGuardrails 1.0.0
*/
public const GuardrailDirections = (GD_INPUT, GD_OUTPUT, GD_BOTH);

#! A single guardrail violation
public hashdecl GuardrailViolation {
    #! Rule name that triggered this violation
    string rule;
    #! Severity: "warning", "high", or "critical"
    string severity;
    #! Human-readable description of the violation
    string detail;
    #! If text was redacted, the redacted version
    *string redacted_text;
    #! Additional metadata (rule-specific)
    *hash<auto> metadata;
}

#! Result from evaluating a guardrail rule or chain
public hashdecl GuardrailResult {
    #! Whether the text passed all rules
    bool passed;
    #! List of violations found
    list<hash<GuardrailViolation>> violations;
    #! Modified text (e.g., after PII redaction); NOTHING if unchanged
    *string modified_text;
    #! Number of rules evaluated
    int rules_evaluated;
    #! Total evaluation duration in milliseconds
    int duration_ms;
}

#! Rule-type registry entry
/** Returned by @ref GuardrailEngine::getRuleTypeRegistry() — one entry per
    registered rule type.  Describes what a rule type does and what
    configuration parameters it accepts so UI tools can render a typed
    editor form for any rule without hard-coding knowledge of each rule
    class.

    The \c config_schema hash uses the DataProvider option schema shape
    (@ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo") so
    the same renderer that drives DataProvider action option forms works
    for guardrail rule configuration forms with no extra glue.

    @since QoreGuardrails 1.0.0
*/
public hashdecl RuleTypeInfo {
    #! The rule type key (e.g. \c "pii", \c "prompt_injection")
    /** Matches the \c type field on @ref GuardrailRuleConfig. */
    string type;

    #! Human-readable display name (Title Case)
    string display_name;

    #! Short plain-text description of what this rule type does
    string short_desc;

    #! Longer markdown description — covers what the rule detects, when it
    #! typically fires, and how to think about its parameters
    string desc;

    #! The rule's natural evaluation direction if no override is set
    /** One of \c "input", \c "output", or \c "both". */
    string default_direction;

    #! DataProvider-option schema for this rule type's \c params hash
    /** Maps parameter name to a
        @ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo"
        describing the parameter's type, default value, allowed values,
        display name, and description.  Empty hash means the rule type
        accepts no configuration parameters.
    */
    hash<string, hash<DataProvider::DataProviderOptionInfo>> config_schema;

    #! The ranges of the numeric parameters of the rule type, if any
    /** A value outside its range is rejected with a \c GUARDRAIL-CONFIG-ERROR exception */
    *hash<string, hash<GuardrailParamRange>> param_ranges;
}

#! The range of the values of a numeric rule parameter
/** @since QoreGuardrails 1.0.0
*/
public hashdecl GuardrailParamRange {
    #! The lowest value allowed
    float min;

    #! The highest value allowed; no limit if not set
    *float max;

    #! If True, \c max itself is not allowed (ex: a threshold that a score in [0.0, 1.0] must exceed)
    bool max_exclusive = False;
}

#! Configuration for a single guardrail rule
public hashdecl GuardrailRuleConfig {
    #! Rule type: "pii", "prompt_injection", "topic_restriction", "output_format",
    #! "toxicity", "hallucination", "action_intent", "task_policy", "grounding"
    string type;
    #! Whether this rule is enabled
    bool enabled = True;
    #! Severity for violations from this rule: one of @ref GuardrailSeverities (@ref GS_WARNING, @ref GS_HIGH,
    #! @ref GS_CRITICAL)
    string severity = GS_HIGH;
    #! Rule-specific parameters
    *hash<auto> params;
    #! When to evaluate: one of @ref GuardrailDirections (@ref GD_INPUT, @ref GD_OUTPUT, @ref GD_BOTH); if not
    #! set, uses the rule's default (e.g., prompt_injection defaults to @ref GD_INPUT)
    *string direction;
    #! If True, a classifier that is not available or fails (ex: no LLM backend, an LLM error) causes the rule to
    #! FAIL instead of pass; use this for high-security deployments where silent pass-through is not acceptable
    *bool fail_closed;
}

#! Abstract base class for guardrail rules
/** Subclasses implement specific detection logic (pattern-based, LLM-based,
    ONNX-based, etc.).

    Each rule declares a default direction (input, output, or both) which
    controls whether it runs during \c evaluateInput() or \c evaluateOutput().
    The direction can be overridden per-rule via \c GuardrailRuleConfig.direction.

    Rules that depend on external services (LLM, ONNX) can be configured to
    fail-closed — blocking content when the service is unavailable instead of
    silently passing.
*/
public class AbstractGuardrailRule {
    private {
        #! The severity level for violations from this rule
        string severity;
        #! Direction override from config (NOTHING = use class default)
        *string direction_override;
        #! Whether to fail when external service is unavailable
        bool fail_closed = False;
    }

    #! Creates the rule with the given severity
    /** @param severity one of @ref GuardrailSeverities

        @throw GUARDRAIL-CONFIG-ERROR the severity is not one of @ref GuardrailSeverities
    */
    constructor(string severity = GS_HIGH) {
        if (!inlist(severity, GuardrailSeverities)) {
            throw "GUARDRAIL-CONFIG-ERROR", sprintf("unknown severity %y; expected: %s", severity,
                GuardrailSeverities.join(", "));
        }
        self.severity = severity;
    }

    #! Returns the rule name (used in violations)
    abstract string getRuleName();

    #! Evaluates the rule against the given text
    /** The violations of the result must not hold what the rule matched or redacted in the text: a violation names
        what was found (its type, the rule's reason), not the value, so that violations can be logged and stored.  A
        rule that redacts (returns the text without what it found as \c modified_text) must also override
        @ref redacts() and @ref redactText(): without them @ref GuardrailEngine cannot remove what the rule redacts
        from the violations of the rules before it, and does not.

        @param text the text to evaluate
        @param ctx optional context (e.g., allowed topics, RAG sources)
        @return a @ref GuardrailResult hash
    */
    abstract hash<GuardrailResult> evaluate(string text, *hash<auto> ctx);

    #! Returns True if the rule redacts what it finds in the text it evaluates
    /** A rule that redacts gives the text without what it found as the \c modified_text of its result, and gives
        the same text from @ref redactText().  This implementation returns False.

        @since QoreGuardrails 1.0.0
    */
    bool redacts() {
        return False;
    }

    #! Removes from a text what this rule removes from the text that it evaluates
    /** @ref GuardrailEngine applies it to the violations that the rules before a redacting rule reported (their
        details, redacted texts and metadata), so that a chain's result does not give back what a later rule
        redacted: an LLM-based rule's reason or an error can quote the text that it checked.

        @param text the text to redact
        @param source the text that the rule checks (or would have checked) in the chain; what the rule finds in it
        is removed from \c text wherever it is quoted literally, also where the rule would not detect it in
        \c text by itself (a quote without the context that a pattern needs)

        @return the text without what this rule redacts; this implementation returns the text unchanged

        @since QoreGuardrails 1.0.0
    */
    string redactText(string text, *string source) {
        return text;
    }

    #! Returns the rule's effective direction
    /** Returns the config override if set, otherwise the class default.
        Subclasses override this to set their natural default.

        @return "input", "output", or "both"
    */
    string getDirection() {
        return direction_override ?? GD_BOTH;
    }

    #! Sets the direction override from config
    /** A direction that is not valid is an error, as the rule would never run otherwise

        @param direction one of @ref GuardrailDirections, or NOTHING for the class default

        @throw GUARDRAIL-CONFIG-ERROR the direction is not one of @ref GuardrailDirections
    */
    setDirection(*string direction) {
        if (exists direction && !inlist(direction, GuardrailDirections)) {
            throw "GUARDRAIL-CONFIG-ERROR", sprintf("unknown direction %y; expected: %s", direction,
                GuardrailDirections.join(", "));
        }
        direction_override = direction;
    }

    #! Returns the configured severity
    string getSeverity() {
        return severity;
    }

    #! Sets whether this rule fails when external services are unavailable
    setFailClosed(bool val) {
        fail_closed = val;
    }

    #! Returns whether this rule fails when external services are unavailable
    bool getFailClosed() {
        return fail_closed;
    }

    #! Returns the DataProvider-option schema for this rule type's \c params hash
    /** Concrete rule subclasses must provide a \c public \c static
        \c getConfigSchema() method returning
        \c hash<string, hash<DataProviderOptionInfo>> describing every
        parameter the subclass's constructor reads out of \c params.

        This base-class implementation returns an empty hash; subclasses
        that accept no parameters can inherit it unchanged, but every
        rule type with tunable parameters must override.

        Qore does not support abstract static methods, so this contract
        cannot be enforced at compile time — the
        @ref GuardrailEngine::getRuleTypeRegistry() aggregator calls the
        static method by name on each registered rule class and will
        include the base-class empty hash for rule types that haven't
        overridden it.

        @return the per-parameter schema, keyed by parameter name

        @since QoreGuardrails 1.0.0
    */
    public static hash<string, hash<DataProviderOptionInfo>> getConfigSchema() {
        return {};
    }

    #! Returns the ranges of the numeric parameters of this rule
    /** A rule with numeric parameters overrides it; the base implementation returns an empty hash

        @since QoreGuardrails 1.0.0
    */
    public static hash<string, hash<GuardrailParamRange>> getParamRanges() {
        return {};
    }

    #! Checks the parameters of a rule against its schema
    /** A rule calls it in its constructor, as a parameter that it does not know, or a value that it does not know or
        that is out of range, would otherwise be ignored or leave the rule checking less than its configuration says

        @param params the parameters of the rule
        @param schema the schema of the parameters (the rule's \c getConfigSchema())
        @param other_keys the parameters that the rule also accepts outside its schema (ex: an alias)
        @param ranges the ranges of the numeric parameters (the rule's \c getParamRanges())

        A parameter with allowed values in the schema must have one of them, unless the schema lets a value be added
        (\c allowed_values_creatable; for a list, \c element_allowed_values_creatable); for a list, each element must
        have one of them; values are compared exactly (case-sensitively).  A numeric value of a parameter with a range
        must be in it (a value of another type is rejected when the rule assigns it)

        @throw GUARDRAIL-CONFIG-ERROR a parameter is not in the schema or in \a other_keys, it has a value that is not
        one of its allowed values, or a value outside its range
    */
    private checkParams(*hash<auto> params, hash<string, hash<DataProviderOptionInfo>> schema,
            *softlist<string> other_keys, *hash<string, hash<GuardrailParamRange>> ranges) {
        foreach hash<auto> i in (params.pairIterator()) {
            *hash<DataProviderOptionInfo> info = schema{i.key};
            if (!info) {
                if (inlist(i.key, other_keys)) {
                    continue;
                }
                throw "GUARDRAIL-CONFIG-ERROR", sprintf("%s rule: unknown parameter %y; expected: %s", getRuleName(),
                    i.key, (keys schema + (other_keys ?? ())).join(", "));
            }
            if (ranges{i.key} && inlist(i.value.typeCode(), (NT_INT, NT_FLOAT, NT_NUMBER))) {
                checkRange(i.key, i.value, ranges{i.key});
            }
            if (!info.allowed_values || !exists i.value) {
                continue;
            }
            bool is_list = i.value.typeCode() == NT_LIST;
            if (is_list ? info.element_allowed_values_creatable : info.allowed_values_creatable) {
                continue;
            }
            list<auto> allowed = map $1.value, info.allowed_values;
            foreach auto value in (is_list ? i.value : (i.value,)) {
                if (!inlist_hard(value, allowed)) {
                    throw "GUARDRAIL-CONFIG-ERROR", sprintf("%s rule: parameter %y has unknown value %y; expected: %s",
                        getRuleName(), i.key, value, allowed.join(", "));
                }
            }
        }
    }

    #! Checks a numeric parameter against its range
    /** A value that is not a number (NaN) is in no range: every comparison with it is false, so the checks are
        written as the negation of the comparisons that a value in the range meets.  An infinite value is in no range
        either: the numeric parameters are scores, thresholds and lengths, for which it has no meaning

        @throw GUARDRAIL-CONFIG-ERROR the value is outside the range, is not a number or is infinite
    */
    private checkRange(string param, auto value, hash<GuardrailParamRange> range) {
        float v = float(value);
        if (!(v >= range.min) || v == @inf@
            || (exists range.max && !(range.max_exclusive ? v < range.max : v <= range.max))) {
            string expected = exists range.max
                ? sprintf("from %s to %s%s", range.min, range.max, range.max_exclusive ? " (exclusive)" : "")
                : sprintf("at least %s", range.min);
            throw "GUARDRAIL-CONFIG-ERROR", sprintf("%s rule: parameter %y has value %y out of range; expected %s",
                getRuleName(), param, value, expected);
        }
    }

    #! Checks that each regular expression of a parameter is a string that compiles
    /** A pattern that does not compile would otherwise be accepted and fail at every evaluation

        @param param the name of the parameter (for the error message)
        @param patterns the patterns: each must be a string
        @param prefix text that the rule puts before each pattern when it uses it
        @param suffix text that the rule puts after each pattern when it uses it

        @throw GUARDRAIL-CONFIG-ERROR a pattern is not a string or does not compile
    */
    private checkPatterns(string param, *list<auto> patterns, string prefix = "", string suffix = "") {
        foreach auto pattern in (patterns) {
            if (pattern.typeCode() != NT_STRING) {
                throw "GUARDRAIL-CONFIG-ERROR", sprintf("%s rule: parameter %y has a pattern that is not a string: %y",
                    getRuleName(), param, pattern);
            }
            try {
                Regex compiled(prefix + pattern + suffix);
                remove compiled;
            } catch (hash<ExceptionInfo> ex) {
                throw "GUARDRAIL-CONFIG-ERROR", sprintf("%s rule: parameter %y has an invalid regular expression %y: "
                    "%s", getRuleName(), param, pattern, ex.desc);
            }
        }
    }

    #! Creates a passing result
    hash<GuardrailResult> makePassResult() {
        return <GuardrailResult>{
            "passed": True,
            "violations": (),
            "rules_evaluated": 1,
            "duration_ms": 0,
        };
    }

    #! Creates a failing result with a single violation
    hash<GuardrailResult> makeFailResult(string detail, *string redacted_text,
            *hash<auto> metadata) {
        return <GuardrailResult>{
            "passed": False,
            "violations": (
                <GuardrailViolation>{
                    "rule": getRuleName(),
                    "severity": severity,
                    "detail": detail,
                    "redacted_text": redacted_text,
                    "metadata": metadata,
                },
            ),
            "modified_text": redacted_text,
            "rules_evaluated": 1,
            "duration_ms": 0,
        };
    }

    #! Calculates elapsed milliseconds since start
    private int getElapsedMs(int start_us) {
        return (clock_get_monotonic_us() - start_us) / 1000;
    }
}

} # namespace QoreGuardrails
