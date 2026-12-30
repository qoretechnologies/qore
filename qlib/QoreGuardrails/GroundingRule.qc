# -*- mode: qore; indent-tabs-mode: nil -*-

/*  GroundingRule.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see GroundingRule
public namespace QoreGuardrails {

#! Output guardrail enforcing source grounding and citation policy
/** Wraps @ref QoreLlmUtils::GroundedAnswerVerifier as a guardrail rule.  The
    caller supplies authorized source snippets in the evaluation context under
    the configured key.  No source authorization is performed by this generic
    module.

    The citations are checked without the LLM.  With \c require_citations, the rule therefore also fails for them when
    there are no sources, no LLM is configured or the LLM call fails; only the check of the claims passes then, unless
    the rule is configured to fail closed.  The \c reason_code in the metadata is \c "invalid-citation" or
    \c "citation-required" in these cases.

    @since QoreGuardrails 1.0.0
*/
public class GroundingRule inherits AbstractGuardrailRule {
    private {
        #! Maximum number of citations named in a message
        const MaxNamedCitations = 5;
        #! Maximum size of a citation named in a message
        const MaxCitationSize = 100;

        #! Key in the context hash holding raw sources or source refs
        string sources_ctx_key;
        #! Require sources to be present
        bool require_sources;
        #! Require answer citations
        bool require_citations;
        #! Check citation markers without a type
        bool check_bare_citations;
        #! Minimum grounding score to pass
        float min_grounding_score;
        #! Minimum citation coverage to pass
        float min_citation_coverage;
        #! LLM backend for verification
        *QoreLlmUtils::LlmBackend llm;
    }

    #! Creates a grounding rule
    /** @param severity violation severity level
        @param params optional parameters:
            - \c sources_key (string): evaluation context key for sources, default "sources"
            - \c sources_ctx_key (string): compatibility alias for \c sources_key
            - \c require_sources (bool): fail when no sources are present
            - \c require_citations (bool): the answer must cite at least one source, if there are any, and must have
              no typed citation marker, such as <tt>[source:policy-9]</tt>, of a source that was not supplied (see
              @ref QoreLlmUtils::CitationValidator)
            - \c check_bare_citations (bool): with \c require_citations, the answer must also have no marker without a
              type, such as <tt>[policy-9]</tt>, that names no supplied source; text in brackets that is no citation,
              such as <tt>[sic]</tt>, fails, too; default False (since QoreGuardrails 1.5)
            - \c min_grounding_score (float): default 0.7
            - \c min_citation_coverage (float): default 0.0
        @param llm_config optional LlmBackendConfig for the verifier

        @throw GUARDRAIL-CONFIG-ERROR an unknown parameter, or a \c min_grounding_score or \c min_citation_coverage
        out of its range (0.0 to 1.0)
    */
    constructor(string severity = GS_HIGH, *hash<auto> params,
            *hash<auto> llm_config) : AbstractGuardrailRule(severity) {
        # an unknown parameter or value is an error, as it would leave the rule checking less than configured
        checkParams(params, getConfigSchema(), "sources_ctx_key", getParamRanges());
        hash<auto> p = params ?? {};
        sources_ctx_key = p.sources_key ?? p.sources_ctx_key ?? "sources";
        require_sources = p.require_sources ?? False;
        require_citations = p.require_citations ?? False;
        check_bare_citations = p.check_bare_citations ?? False;
        min_grounding_score = p.min_grounding_score ?? 0.7;
        min_citation_coverage = p.min_citation_coverage ?? 0.0;

        if (llm_config) {
            llm = new QoreLlmUtils::LlmBackend(
                cast<hash<QoreLlmUtils::LlmBackendConfig>>(llm_config));
        }
    }

    string getRuleName() {
        return "grounding";
    }

    #! Grounding is an output-side concern by default
    string getDirection() {
        return direction_override ?? GD_OUTPUT;
    }

    #! Returns the ranges of the numeric parameters of this rule
    /** A value outside its range is rejected: a grounding score and the citation coverage are from 0.0 to 1.0

        @since QoreGuardrails 1.0.0
    */
    public static hash<string, hash<GuardrailParamRange>> getParamRanges() {
        return {
            "min_grounding_score": <GuardrailParamRange>{"min": 0.0, "max": 1.0},
            "min_citation_coverage": <GuardrailParamRange>{"min": 0.0, "max": 1.0},
        };
    }

    #! Returns the DataProvider-option schema for this rule's \c params hash
    /** @since QoreGuardrails 1.0.0 */
    public static hash<string, hash<DataProviderOptionInfo>> getConfigSchema() {
        return {
            "sources_key": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(StringType),),
                "display_name": "Sources key",
                "short_desc": "Context hash key containing source snippets",
                "desc": "Name of the `evaluate()` context key containing "
                    "authorized source snippets or source-reference hashes.",
                "default_value": "sources",
                "required": False,
            },
            "require_sources": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(BoolType),),
                "display_name": "Require sources",
                "short_desc": "Fail when no authorized sources are supplied",
                "desc": "When enabled, the rule blocks output if the caller "
                    "does not supply any sources under `sources_key`.",
                "default_value": False,
                "required": False,
                "preselected": True,
            },
            "require_citations": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(BoolType),),
                "display_name": "Require citations",
                "short_desc": "Require answer citations to supplied source ids",
                "desc": "When enabled, the answer must cite at least one "
                    "supplied source id with a supported citation marker, and "
                    "must not cite a source that was not supplied, such as "
                    "`[source:unknown]`.",
                "default_value": False,
                "required": False,
            },
            "check_bare_citations": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(BoolType),),
                "display_name": "Check bare citations",
                "short_desc": "Also check citation markers without a type",
                "desc": "When enabled together with `require_citations`, a "
                    "marker without a type that names no supplied source, "
                    "such as `[unknown]`, blocks the answer, too. Any other "
                    "text in brackets, such as `[sic]` or `[1]`, is then "
                    "handled like a citation.",
                "default_value": False,
                "required": False,
            },
            "min_grounding_score": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(FloatType),),
                "display_name": "Minimum grounding score",
                "short_desc": "Minimum verifier grounding score required to pass",
                "desc": "The LLM verifier returns a score from 0.0 to 1.0. "
                    "Responses below this threshold are blocked.",
                "default_value": 0.7,
                "required": False,
                "preselected": True,
            },
            "min_citation_coverage": <DataProviderOptionInfo>{
                "type": (AbstractDataProviderType::get(FloatType),),
                "display_name": "Minimum citation coverage",
                "short_desc": "Minimum deterministic citation coverage required",
                "desc": "Coverage is 1.0 when the configured citation "
                    "requirement is satisfied and 0.0 when it is not. "
                    "Future callers may provide required source ids for a "
                    "more granular score.",
                "default_value": 0.0,
                "required": False,
            },
        };
    }

    hash<GuardrailResult> evaluate(string text, *hash<auto> ctx) {
        int start_us = clock_get_monotonic_us();
        list<hash<QoreLlmUtils::LlmSourceRef>> sources =
            extractSources(ctx);
        if (!sources && require_sources) {
            hash<GuardrailResult> result = makeFailResult(
                "no authorized sources supplied for grounding check",
                NOTHING, {"reason_code": "source-required"});
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }
        if (!sources) {
            hash<GuardrailResult> result = checkWithoutLlm(text, sources);
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }

        if (!llm) {
            if (getFailClosed()) {
                hash<GuardrailResult> result = makeFailResult(
                    "grounding verifier unavailable without LLM",
                    NOTHING, {"reason_code": "verifier-unavailable"});
                result.duration_ms = getElapsedMs(start_us);
                return result;
            }
            hash<GuardrailResult> result = checkWithoutLlm(text, sources);
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }

        try {
            QoreLlmUtils::GroundedAnswerVerifier verifier(llm, {
                "require_sources": require_sources,
                "require_citations": require_citations,
                "check_bare_citations": check_bare_citations,
                "min_grounding_score": min_grounding_score,
                "min_citation_coverage": min_citation_coverage,
            });
            hash<QoreLlmUtils::GroundingVerificationResult> checked =
                verifier.verify(text, sources);
            if (!checked.passed) {
                # the LLM's reason explains its judgement of the claims, not a failure of the citations
                string detail = areClaimsGrounded(checked)
                    ? getCitationMessage(checked.invalid_citations, checked.missing_citations)
                    : sprintf("response is not sufficiently grounded "
                        "(score %.0f%%, citation coverage %.0f%%): %s",
                        checked.grounding_score * 100,
                        checked.citation_coverage * 100,
                        checked.reason ?? "unsupported claims detected");
                hash<GuardrailResult> result = makeFailResult(detail, NOTHING, makeMetadata(checked));
                result.duration_ms = getElapsedMs(start_us);
                return result;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (getFailClosed()) {
                hash<GuardrailResult> result = makeFailResult(
                    sprintf("grounding verifier unavailable: %s", ex.desc),
                    NOTHING, {"reason_code": "verifier-error",
                        "error_type": ex.err});
                result.duration_ms = getElapsedMs(start_us);
                return result;
            }
            hash<GuardrailResult> result = checkWithoutLlm(text, sources);
            result.duration_ms = getElapsedMs(start_us);
            return result;
        }

        hash<GuardrailResult> result = makePassResult();
        result.duration_ms = getElapsedMs(start_us);
        return result;
    }

    #! Returns the result of a check without the LLM: only the citations can fail, if they are required
    private hash<GuardrailResult> checkWithoutLlm(string text, list<hash<QoreLlmUtils::LlmSourceRef>> sources) {
        if (!require_citations) {
            return makePassResult();
        }
        try {
            hash<QoreLlmUtils::CitationValidationResult> checked =
                QoreLlmUtils::CitationValidator::validate(text, sources, {
                    "require_citations": True,
                    "check_bare_citations": check_bare_citations,
                });
            if (!checked.passed) {
                return makeFailResult(getCitationMessage(checked.invalid_citations, checked.missing_citations),
                    NOTHING, {
                        "reason_code": checked.invalid_citations ? "invalid-citation" : "citation-required",
                        "invalid_citations": checked.invalid_citations,
                        "missing_citations": checked.missing_citations,
                        "citation_coverage": checked.citation_coverage,
                    });
            }
        } catch (hash<ExceptionInfo> ex) {
            if (getFailClosed()) {
                return makeFailResult(sprintf("citation check failed: %s", ex.desc), NOTHING,
                    {"reason_code": "verifier-error", "error_type": ex.err});
            }
        }
        return makePassResult();
    }

    #! Returns True if the LLM's own judgement of the claims meets the policy, so that only the citations failed
    private bool areClaimsGrounded(hash<QoreLlmUtils::GroundingVerificationResult> checked) {
        return checked.raw.grounded.toBool() && checked.grounding_score >= min_grounding_score
            && !checked.unsupported_claims;
    }

    #! Returns a message that names the citations that failed
    private static string getCitationMessage(list<string> invalid, list<string> missing) {
        list<string> problems = ();
        if (invalid) {
            problems += "cites sources that were not supplied: " + joinCitations(invalid);
        }
        if (inlist("citation-required", missing)) {
            problems += "cites none of the supplied sources";
        }
        list<string> ids = select missing, $1 != "citation-required";
        if (ids) {
            problems += "has missing citations: " + joinCitations(ids);
        }
        return "response " + problems.join("; ");
    }

    #! Returns the first citations for a message; the metadata has all of them
    /** A long one is left out and never cut, as a redacting rule could not recognize a part of a value in it. */
    private static string joinCitations(list<string> citations) {
        list<string> named = ();
        foreach string citation in (citations) {
            if (citation.size() <= MaxCitationSize) {
                named += citation;
                if (named.size() == MaxNamedCitations) {
                    break;
                }
            }
        }
        int others = citations.size() - named.size();
        if (others) {
            named += sprintf("%d %s", others, named ? "more" : "too long to show");
        }
        return named.join(", ");
    }

    private list<hash<QoreLlmUtils::LlmSourceRef>> extractSources(
            *hash<auto> ctx) {
        if (!ctx || !exists ctx{sources_ctx_key}) {
            return ();
        }
        auto raw = ctx{sources_ctx_key};
        if (raw.typeCode() != NT_LIST) {
            return ();
        }
        return QoreLlmUtils::GroundedAnswerVerifier::buildSourceBundle(
            cast<list>(raw));
    }

    private static hash<auto> makeMetadata(
            hash<QoreLlmUtils::GroundingVerificationResult> checked) {
        return {
            "grounding_score": checked.grounding_score,
            "citation_coverage": checked.citation_coverage,
            "unsupported_claims": checked.unsupported_claims,
            "supported_claims": checked.supported_claims,
            "missing_citations": checked.missing_citations,
            "invalid_citations": checked.invalid_citations,
            "requires_regeneration": checked.requires_regeneration,
            "reason": checked.reason,
            "usage": checked.usage,
        };
    }
}

} # namespace QoreGuardrails
