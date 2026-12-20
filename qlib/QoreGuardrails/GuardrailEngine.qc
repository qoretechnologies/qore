# -*- mode: qore; indent-tabs-mode: nil -*-

/*  GuardrailEngine.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see GuardrailEngine
public namespace QoreGuardrails {

#! Orchestrates a chain of guardrail rules
/** Evaluates rules in order, collecting violations. By default, short-circuits
    on the first critical violation. Set \c evaluate_all to override.

    A rule that redacts what it finds (@ref QoreGuardrails::PiiDetector "PiiDetector" with the \c "redact" action)
    gives the rules after it the redacted text, and removes what it redacts from the violations of the rules before
    it as well (their details, redacted texts and the strings of their metadata), as an LLM-based rule's reason or
    an error can quote the text that it checked.  It removes the values that it finds in the text that it checks
    wherever they are quoted literally, and the values that it detects in the quoting strings themselves.  This is
    best effort: a quote that changes a value (escapes, truncates or rewords it) is not recognized.  The redacting
    rules after a critical violation that ends the chain (without \c evaluate_all) do not run, but still remove
    what they would have redacted from the violations returned.

    Rules are filtered by direction: \c evaluateInput() only runs rules with
    direction @ref GD_INPUT or @ref GD_BOTH, and \c evaluateOutput() only runs rules with
    direction @ref GD_OUTPUT or @ref GD_BOTH.

    @par Example: Build and run a guardrail chain
    @code{.py}
GuardrailEngine engine((
    <GuardrailRuleConfig>{
        "type": "pii",
        "severity": GS_CRITICAL,
        "params": {"action": "block"},
    },
    <GuardrailRuleConfig>{"type": "prompt_injection", "severity": GS_CRITICAL},
    <GuardrailRuleConfig>{
        "type": "output_format",
        "severity": GS_HIGH,
        "params": {"max_length": 5000},
    },
));

# prompt_injection runs, output_format is skipped (output-only rule)
hash<GuardrailResult> input_result = engine.evaluateInput("user message...");

# output_format runs, prompt_injection is skipped (input-only rule)
hash<GuardrailResult> output_result = engine.evaluateOutput("ai response...");
    @endcode
*/
public class GuardrailEngine {
    public {
        #! The global options of the engine, with the type code of each one's value
        const GlobalOptions = {
            "evaluate_all": NT_BOOLEAN,
            "fail_closed": NT_BOOLEAN,
            "llm_config": NT_HASH,
        };
    }

    private {
        #! Ordered list of rules to evaluate
        list<AbstractGuardrailRule> rules;
        #! Whether to evaluate all rules even after a critical failure
        bool evaluate_all;
    }

    #! Creates a GuardrailEngine with the given rule configurations
    /** @param rule_configs list of rule configurations
        @param global_options optional global settings:
            - \c evaluate_all (bool): if True, evaluate all rules even after
              critical violations (default False)
            - \c fail_closed (bool): global default for fail-closed mode
              (can be overridden per-rule)
            - \c llm_config (hash): LlmBackendConfig for LLM-based rules

        @throw GUARDRAIL-CONFIG-ERROR if a global option is unknown or has a value of another type, a rule type,
        severity or direction is unknown, a rule parameter or a value of a parameter with allowed values (ex: the
        \c mode of a \c toxicity rule, the \c types of a \c pii rule) is unknown, a numeric rule parameter is out of
        its range (see @ref RuleTypeInfo::param_ranges), or a rule's regular expression does not compile
    */
    constructor(list<hash<GuardrailRuleConfig>> rule_configs,
            *hash<auto> global_options) {
        # an unknown global option would be ignored (ex: a misspelled fail_closed would leave every rule fail-open)
        foreach string key in (keys global_options) {
            if (!GlobalOptions{key}) {
                throw "GUARDRAIL-CONFIG-ERROR", sprintf("unknown global option %y; expected: %s", key,
                    (keys GlobalOptions).join(", "));
            }
            if (exists global_options{key} && global_options{key}.typeCode() != GlobalOptions{key}) {
                # the value is not shown, as it can hold a credential (ex: an API key given as llm_config)
                throw "GUARDRAIL-CONFIG-ERROR", sprintf("global option %y must be a %s; got a value of type %s", key,
                    GlobalOptions{key} == NT_BOOLEAN ? "bool" : "hash", global_options{key}.type());
            }
        }
        evaluate_all = global_options.evaluate_all ?? False;
        rules = ();

        foreach hash<GuardrailRuleConfig> config in (rule_configs) {
            if (!config.enabled) {
                continue;
            }
            AbstractGuardrailRule rule = createRule(config, global_options);

            # Apply direction override from config; an empty direction is not valid either
            if (exists config.direction) {
                rule.setDirection(config.direction);
            }

            # Apply fail-closed setting
            bool fc = config.fail_closed ?? global_options.fail_closed ?? False;
            rule.setFailClosed(fc);

            push rules, rule;
        }
    }

    #! Evaluates input text against rules with direction "input" or "both"
    /** @param text the input text to check
        @param ctx optional context for rule evaluation
        @return a @ref GuardrailResult hash
    */
    hash<GuardrailResult> evaluateInput(string text, *hash<auto> ctx) {
        return evaluateRules(text, ctx, GD_INPUT);
    }

    #! Evaluates output text against rules with direction "output" or "both"
    /** @param text the output text to check
        @param ctx optional context (e.g., RAG sources for hallucination check)
        @return a @ref GuardrailResult hash
    */
    hash<GuardrailResult> evaluateOutput(string text, *hash<auto> ctx) {
        return evaluateRules(text, ctx, GD_OUTPUT);
    }

    #! Returns the number of configured rules
    int getRuleCount() {
        return rules.size();
    }

    #! Returns the registry of built-in rule types with their config schemas
    /** Aggregates @ref RuleTypeInfo entries for every built-in rule class.
        UI tools use this to render a typed form when an operator is
        editing a guardrail rule chain: for each rule type the returned
        hash carries a human-readable \c display_name, a markdown
        \c desc, the rule's natural \c default_direction, and a
        \c config_schema shaped exactly like a DataProvider option hash
        so the existing option-form renderer handles it with no
        rule-type-specific code.

        @return a hash keyed by rule-type string
            (\c "pii", \c "prompt_injection", \c "topic_restriction",
            \c "output_format", \c "toxicity", \c "hallucination",
            \c "action_intent", \c "task_policy", \c "grounding") where each value is a
            @ref RuleTypeInfo describing that rule type

        @par Example
        @code{.py}
hash<string, hash<RuleTypeInfo>> registry = GuardrailEngine::getRuleTypeRegistry();
foreach hash<RuleTypeInfo> info in (registry.iterator()) {
    printf("%s — %s\n", info.display_name, info.short_desc);
    foreach hash<auto> p in (info.config_schema.pairIterator()) {
        printf("  %s (%s): %s\n", p.key,
            p.value.type[0].getName(), p.value.short_desc);
    }
}
        @endcode

        @since QoreGuardrails 1.0.0
    */
    public static hash<string, hash<RuleTypeInfo>> getRuleTypeRegistry() {
        return {
            "pii": <RuleTypeInfo>{
                "type": "pii",
                "display_name": "PII detection",
                "short_desc": "Detects personal data (email, phone, SSN, "
                    "credit card, IBAN, and custom patterns) in user "
                    "messages",
                "desc": "Scans the text for personally identifiable "
                    "information using regex patterns with optional "
                    "mathematical validation (Luhn checksum for credit "
                    "cards, mod-97 for IBANs).  The built-in patterns "
                    "cover the most common types; you can add your own "
                    "via the `custom_patterns` parameter.  Action mode "
                    "controls whether a match redacts (replace with "
                    "placeholder), blocks (reject the whole request), or "
                    "just logs the violation.",
                "default_direction": GD_BOTH,
                "config_schema": PiiDetector::getConfigSchema(),
            },
            "prompt_injection": <RuleTypeInfo>{
                "type": "prompt_injection",
                "display_name": "Prompt injection detection",
                "short_desc": "Detects attempts to override the system "
                    "prompt, jailbreak the assistant, or smuggle "
                    "instructions via user input",
                "desc": "Scans user messages for prompt-injection patterns "
                    "(instruction-override language, role-play escape "
                    "attempts, jailbreak templates) and optionally runs "
                    "an LLM classifier in parallel.  Recommended for "
                    "every public-facing endpoint where untrusted users "
                    "can control the input.",
                "default_direction": GD_INPUT,
                "config_schema": PromptInjectionDetector::getConfigSchema(),
                "param_ranges": PromptInjectionDetector::getParamRanges(),
            },
            "topic_restriction": <RuleTypeInfo>{
                "type": "topic_restriction",
                "display_name": "Topic restriction",
                "short_desc": "Blocks user messages that don't match one "
                    "of the endpoint's allowed topics",
                "desc": "Uses an LLM classifier to decide whether each "
                    "user message is on-topic for the endpoint's "
                    "configured purpose.  Off-topic messages are blocked "
                    "before they reach the main LLM.  Use this for "
                    "endpoints with a narrow remit (customer support for "
                    "a specific product, order tracking, tech help) "
                    "where you want to politely refuse out-of-scope "
                    "requests.",
                "default_direction": GD_INPUT,
                "config_schema": TopicRestrictionRule::getConfigSchema(),
            },
            "output_format": <RuleTypeInfo>{
                "type": "output_format",
                "display_name": "Output format enforcement",
                "short_desc": "Validates LLM responses against length "
                    "limits and regex patterns",
                "desc": "Checks the LLM response against pattern-based "
                    "constraints: maximum/minimum length, forbidden "
                    "patterns that must NOT appear (e.g. internal URLs, "
                    "system prompt text), and required patterns that "
                    "MUST appear (e.g. disclaimer footers, citation "
                    "markers).  Fails the response if any constraint "
                    "is violated.",
                "default_direction": GD_OUTPUT,
                "config_schema": OutputFormatEnforcer::getConfigSchema(),
                "param_ranges": OutputFormatEnforcer::getParamRanges(),
            },
            "toxicity": <RuleTypeInfo>{
                "type": "toxicity",
                "display_name": "Toxicity detection",
                "short_desc": "Detects toxic, harmful, or abusive language "
                    "in user messages or LLM responses",
                "desc": "Classifies text toxicity with an LLM classifier.  "
                    "Useful for moderation "
                    "on both the input side (reject abusive user "
                    "messages before they reach the LLM) and the output "
                    "side (catch the rare case where the LLM itself "
                    "produces inappropriate content).",
                "default_direction": GD_BOTH,
                "config_schema": ToxicityDetector::getConfigSchema(),
                "param_ranges": ToxicityDetector::getParamRanges(),
            },
            "hallucination": <RuleTypeInfo>{
                "type": "hallucination",
                "display_name": "Hallucination detection",
                "short_desc": "Validates LLM responses against the source "
                    "texts retrieved by the RAG pipeline",
                "desc": "For RAG endpoints, asks a grounding LLM to rate "
                    "how well the response is supported by the source "
                    "passages retrieved for the user's query.  "
                    "Responses below the configured grounding-score "
                    "threshold are flagged as hallucinations.  Requires "
                    "the RAG pipeline to stash the source texts in the "
                    "evaluation context under the configured key.",
                "default_direction": GD_OUTPUT,
                "config_schema": HallucinationDetector::getConfigSchema(),
                "param_ranges": HallucinationDetector::getParamRanges(),
            },
            "action_intent": <RuleTypeInfo>{
                "type": "action_intent",
                "display_name": "Action-intent classification",
                "short_desc": "Classifies the user turn as read-only, "
                    "action-requested, or confirmation-required; fails "
                    "the rule when the classified intent is in the "
                    "configured block list",
                "desc": "Asks an LLM to classify the user's intent "
                    "against a canonical three-label taxonomy.  "
                    "Typical use is to refuse destructive tool "
                    "dispatches when the user's phrasing is ambiguous "
                    "(`confirmation-required`) or clearly "
                    "informational (`read-only`).  Adds one LLM round-"
                    "trip per evaluation; for callers that already run "
                    "a classifier LLM call (planning prompts etc.), "
                    "prefer embedding "
                    "`QoreLlmUtils::ActionIntentClassifier::getPromptFragment()` "
                    "directly and reading the `INTENT:` label off the "
                    "existing response instead of adding this rule.",
                "default_direction": GD_INPUT,
                "config_schema": ActionIntentRule::getConfigSchema(),
            },
            "task_policy": <RuleTypeInfo>{
                "type": "task_policy",
                "display_name": "Semantic task policy",
                "short_desc": "Blocks user messages outside an application-defined "
                    "semantic domain or task policy",
                "desc": "Uses a language-independent LLM classifier to compare "
                    "each user message with the configured allowed domains, "
                    "allowed tasks, and blocked task categories.  This rule "
                    "is intended for endpoints with a narrow remit where "
                    "requests outside the product, operational domain, or "
                    "task category should be refused before the main LLM "
                    "sees the input.",
                "default_direction": GD_INPUT,
                "config_schema": TaskPolicyRule::getConfigSchema(),
                "param_ranges": TaskPolicyRule::getParamRanges(),
            },
            "grounding": <RuleTypeInfo>{
                "type": "grounding",
                "display_name": "Grounded answer verification",
                "short_desc": "Verifies AI responses against supplied source "
                    "snippets and optional citation requirements",
                "desc": "Uses a grounding verifier to check whether factual "
                    "claims in an AI response are supported by the source "
                    "bundle supplied in the evaluation context.  It can fail "
                    "closed when no sources are present, require citations to "
                    "authorized source ids, and return structured metadata "
                    "about unsupported claims and citation coverage.",
                "default_direction": GD_OUTPUT,
                "config_schema": GroundingRule::getConfigSchema(),
                "param_ranges": GroundingRule::getParamRanges(),
            },
        };
    }

    #! Evaluates rules matching the given phase direction
    private hash<GuardrailResult> evaluateRules(string text, *hash<auto> ctx,
            string phase) {
        int start_us = clock_get_monotonic_us();
        list<hash<GuardrailViolation>> all_violations = ();
        *string current_text = NOTHING;
        int evaluated = 0;
        bool passed = True;

        # the rules of the phase, in order
        list<AbstractGuardrailRule> phase_rules = select rules, $1.getDirection() == GD_BOTH
            || $1.getDirection() == phase;
        for (int i = 0; i < phase_rules.size(); ++i) {
            AbstractGuardrailRule rule = phase_rules[i];

            # Use modified text from previous rule if available
            string eval_text = current_text ?? text;
            hash<GuardrailResult> result = rule.evaluate(eval_text, ctx);
            ++evaluated;

            # what a redacting rule removes is removed from the violations of the rules before it as well, whose
            # details and metadata can quote the text that they checked
            if (all_violations && rule.redacts()) {
                all_violations = map redactViolation($1, rule, eval_text), all_violations;
            }
            if (result.violations) {
                all_violations += result.violations;
            }
            if (result.modified_text.val()) {
                current_text = result.modified_text;
            }
            if (!result.passed) {
                passed = False;
                # Short-circuit on critical violations unless evaluate_all is set
                if (!evaluate_all && hasCriticalViolation(result.violations)) {
                    # the redacting rules that do not run still remove what they would have redacted from the
                    # violations returned; the text is not returned redacted, as the check failed
                    foreach AbstractGuardrailRule later in (phase_rules[i + 1..]) {
                        if (all_violations && later.redacts()) {
                            all_violations = map redactViolation($1, later, current_text ?? text),
                                all_violations;
                        }
                    }
                    break;
                }
            }
        }

        int elapsed_ms = (clock_get_monotonic_us() - start_us) / 1000;

        return <GuardrailResult>{
            "passed": passed,
            "violations": all_violations,
            "modified_text": current_text,
            "rules_evaluated": evaluated,
            "duration_ms": elapsed_ms,
        };
    }

    #! Returns the violation with what the given rule redacts removed from its texts
    private static hash<GuardrailViolation> redactViolation(hash<GuardrailViolation> v, AbstractGuardrailRule rule,
            string source) {
        v.detail = rule.redactText(v.detail, source);
        if (exists v.redacted_text) {
            v.redacted_text = rule.redactText(v.redacted_text, source);
        }
        if (v.metadata) {
            v.metadata = redactValue(v.metadata, rule, source);
        }
        return v;
    }

    #! Returns the value with what the given rule redacts removed from every string in it
    private static auto redactValue(auto v, AbstractGuardrailRule rule, string source) {
        switch (v.typeCode()) {
            case NT_STRING:
                return rule.redactText(v, source);
            case NT_HASH: {
                hash<auto> h = {};
                foreach hash<auto> i in (v.pairIterator()) {
                    h{i.key} = redactValue(i.value, rule, source);
                }
                return h;
            }
            case NT_LIST: {
                list<auto> l = ();
                foreach auto e in (v) {
                    push l, redactValue(e, rule, source);
                }
                return l;
            }
        }
        return v;
    }

    #! Checks if any violation has critical severity
    private bool hasCriticalViolation(list<hash<GuardrailViolation>> violations) {
        foreach hash<GuardrailViolation> v in (violations) {
            if (v.severity == GS_CRITICAL) {
                return True;
            }
        }
        return False;
    }

    #! Creates a rule instance from configuration
    private AbstractGuardrailRule createRule(hash<GuardrailRuleConfig> config,
            *hash<auto> global_options) {
        switch (config.type) {
            case "pii":
                return new PiiDetector(config.severity, config.params);
            case "prompt_injection":
                return new PromptInjectionDetector(config.severity, config.params,
                    global_options.llm_config);
            case "topic_restriction":
                return new TopicRestrictionRule(config.severity, config.params,
                    global_options.llm_config);
            case "output_format":
                return new OutputFormatEnforcer(config.severity, config.params);
            case "toxicity":
                return new ToxicityDetector(config.severity, config.params,
                    global_options.llm_config);
            case "hallucination":
                return new HallucinationDetector(config.severity, config.params,
                    global_options.llm_config);
            case "action_intent":
                return new ActionIntentRule(config.severity, config.params,
                    global_options.llm_config);
            case "task_policy":
                return new TaskPolicyRule(config.severity, config.params,
                    global_options.llm_config);
            case "grounding":
                return new GroundingRule(config.severity, config.params,
                    global_options.llm_config);
        }
        throw "GUARDRAIL-CONFIG-ERROR",
            sprintf("unknown rule type %y; expected: pii, prompt_injection, "
                "topic_restriction, output_format, toxicity, hallucination, "
                "action_intent, task_policy, grounding",
                config.type);
    }
}

} # namespace QoreGuardrails
