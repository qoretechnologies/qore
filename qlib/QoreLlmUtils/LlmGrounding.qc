# -*- mode: qore; indent-tabs-mode: nil -*-

/*  LlmGrounding.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see GroundedAnswerVerifier
public namespace QoreLlmUtils {

#! Source snippet supplied to grounding and citation checks
public hashdecl LlmSourceRef {
    #! Stable source id used in answer citations
    string source_id;
    #! Human-readable title
    string title;
    #! Optional source URI
    *string uri;
    #! Optional visibility/scope label supplied by the caller
    *string scope;
    #! Optional content hash for external content-reference workflows
    *string content_hash;
    #! Source snippet visible to the verifier
    string snippet;
    #! Optional caller metadata; must not contain secrets
    *hash<auto> metadata;
}

#! Result from deterministic citation validation
public hashdecl CitationValidationResult {
    #! True when citation requirements pass
    bool passed;
    #! Source ids cited by the answer and present in the supplied source bundle
    list<string> cited_source_ids;
    #! Citation markers that name no supplied source id, as written in the answer
    /** Each marker is listed once, in order of appearance (for example <tt>[source:policy-9]</tt>); see
        @ref CitationValidator for the markers that are checked.
    */
    list<string> invalid_citations;
    #! Required citation ids that were not found
    list<string> missing_citations;
    #! Coarse citation coverage score from 0.0 to 1.0
    float citation_coverage = 0.0;
}

#! Result from LLM-backed grounding verification
public hashdecl GroundingVerificationResult {
    #! True when the answer satisfies grounding and citation policy
    bool passed;
    #! LLM-assessed grounding score from 0.0 to 1.0
    float grounding_score = 0.0;
    #! LLM-extracted supported factual claims
    list<string> supported_claims;
    #! LLM-extracted unsupported factual claims
    list<string> unsupported_claims;
    #! Missing citation ids or citation requirement failures
    list<string> missing_citations;
    #! Citation markers that name no supplied source id; see @ref CitationValidationResult::invalid_citations
    list<string> invalid_citations;
    #! Coarse citation coverage score from 0.0 to 1.0
    float citation_coverage = 0.0;
    #! True when a caller should retry/regenerate before refusing
    bool requires_regeneration = False;
    #! Short human-readable explanation
    *string reason;
    #! Raw parsed verifier payload
    hash<auto> raw = {};
    #! Provider usage returned by the verifier LLM call
    hash<auto> usage = {};
}

#! Deterministic helper for citation marker validation
/** The validator intentionally does not know any product-specific citation
    syntax.  It accepts a citation when the answer contains a supplied
    \c source_id either directly in square brackets (for example
    <tt>[source-1]</tt>) or in a typed marker (for example <tt>[source:source-1]</tt>,
    <tt>[doc:source-1]</tt>, <tt>[artifact:source-1]</tt>, or
    <tt>[tool:source-1]</tt>).

    Marker types and ids are compared exactly, including upper and lower case and white space, and one marker names one
    id.  An id can contain \c ":" and brackets; a marker of a supplied id is always valid, also if the id itself looks
    like a typed marker (for example <tt>[doc:y]</tt> for the id \c "doc:y").

    Other markers are reported in @ref CitationValidationResult::invalid_citations "invalid_citations":
    - a typed marker whose id was not supplied is always reported, also with an empty source list
    - a bare marker, such as <tt>[policy-9]</tt>, is reported only with the option \c check_bare_citations, as texts
      also use brackets for other purposes, such as <tt>[sic]</tt>, <tt>[1]</tt> or the text of a link; brackets
      without text are not reported
    - a reported marker ends at the first \c "]"; one that is not closed before the end of the text or before the next
      marker (of a supplied id or with a type; for a bare marker, before any other marker) is not reported

    The reported markers make the validation fail only if citations are required (\c require_citations).

    @since QoreLlmUtils 1.0.0
*/
public class CitationValidator {
    private {
        #! Beginnings of typed markers
        const MarkerTypes = ("source:", "doc:", "artifact:", "tool:");
    }

    #! Validates citations in an answer against a supplied source bundle
    /** @param answer answer text to validate
        @param sources authorized source references
        @param opts optional settings:
            - \c require_citations (bool, default false): the answer must cite at least one supplied source, if there
              are any, and must have no invalid citations
            - \c required_source_ids (list<string>): ids that the answer must cite
            - \c check_bare_citations (bool, default false): also report bare markers such as <tt>[policy-9]</tt>
              that name no supplied source as invalid citations (since QoreLlmUtils 1.7)

        @return citation validation result; invalid citations are listed with any options, but \c passed is
        @ref False for them only with \c require_citations

        @throw INVALID-ENCODING the answer or a source id is not valid in its character encoding
    */
    public static hash<CitationValidationResult> validate(string answer,
            list<hash<LlmSourceRef>> sources, *hash<auto> opts = NOTHING) {
        hash<auto> options = opts ?? {};
        hash<string, bool> allowed;
        foreach hash<LlmSourceRef> source in (sources) {
            allowed{source.source_id} = True;
        }

        list<string> ids = keys allowed ?? ();
        hash<string, bool> found;
        list<string> invalid = scanMarkers(answer, ids, options.check_bare_citations ?? False, \found);
        list<string> cited = map $1, ids, found{$1};

        list<string> required = normalizeStringList(
            options.required_source_ids);
        list<string> missing = ();
        foreach string source_id in (required) {
            if (!inlist(source_id, cited)) {
                missing += source_id;
            }
        }

        bool require_citations = options.require_citations ?? False;
        if (require_citations && sources && !cited && !missing) {
            missing += "citation-required";
        }

        float coverage;
        if (required) {
            coverage = required.size() == 0 ? 1.0
                : ((required.size() - missing.size()).toFloat()
                    / required.size().toFloat());
        } else if (require_citations && sources) {
            coverage = cited ? 1.0 : 0.0;
        } else {
            coverage = 1.0;
        }

        return <CitationValidationResult>{
            "passed": !missing && !(require_citations && invalid),
            "cited_source_ids": cited,
            "invalid_citations": invalid,
            "missing_citations": missing,
            "citation_coverage": coverage,
        };
    }

    #! Finds the cited ids and returns the markers that name no supplied id
    /** The text is read once from start to end as single bytes, as an offset in a UTF-8 string is found by counting
        its characters.

        @param answer the text to scan
        @param ids the supplied source ids
        @param check_bare also return bare markers
        @param cited the ids found are added here as keys
    */
    private static list<string> scanMarkers(string answer, list<string> ids, bool check_bare,
            reference<hash<string, bool>> cited) {
        # the ids by the text between the brackets of the markers that cite them
        hash<string, list<string>> known;
        int type_size = max(map $1.size(), MarkerTypes);
        int max_size = 0;
        int max_brackets = 0;
        foreach string id in (ids) {
            if (id == "") {
                continue;
            }
            foreach string type in (("",) + MarkerTypes) {
                string body = toBytes(type + id);
                string key = getKey(body);
                known{key} = (known{key} ?? ()) + id;
                max_size = max(max_size, body.size());
            }
            max_brackets = max(max_brackets, id.size() - replace(id, "]", "").size());
        }

        string text = toBytes(answer);
        list<string> invalid = ();
        hash<string, bool> seen;
        # the start of the open marker that names no supplied id
        int start = -1;
        bool typed = False;
        # the end of the last marker that cites a supplied id
        int cited_end = -1;

        int open = text.find("[");
        int close = text.find("]");
        while (close >= 0 && (open >= 0 || start >= 0)) {
            if (open < 0 || close < open) {
                if (start >= 0) {
                    string marker = text.substr(start, close - start + 1);
                    string key = getKey(marker);
                    bool blank = !typed && trim(marker.substr(1, marker.size() - 2)) == "";
                    if (!blank && !seen{key}) {
                        seen{key} = True;
                        invalid += force_encoding(marker, "UTF-8");
                    }
                    start = -1;
                }
                close = text.find("]", max(open, close) + 1);
                continue;
            }

            int size = close - open - 1;
            int end = -1;
            if (size <= max_size) {
                # an id can contain "]", so that its marker can end at a later one
                string window = text.substr(open + 1, max_size + 1);
                for (int i = 0; i <= max_brackets && size >= 0; ++i) {
                    *list<string> found = known{getKey(window.substr(0, size))};
                    if (found) {
                        map cited{$1} = True, found;
                        end = open + 1 + size;
                    }
                    size = window.find("]", size + 1);
                }
            }

            if (end >= 0) {
                cited_end = max(cited_end, end);
                start = -1;
            } else if (open > cited_end) {
                string head = text.substr(open + 1, type_size);
                if (inlist(head.substr(0, head.find(":") + 1), MarkerTypes)) {
                    start = open;
                    typed = True;
                } else if (check_bare && (start < 0 || !typed)) {
                    start = open;
                    typed = False;
                }
            }
            open = text.find("[", open + 1);
        }
        return invalid;
    }

    #! Returns the UTF-8 bytes of a text as a string with one character for each byte
    private static string toBytes(string text) {
        return force_encoding(convert_encoding(text, "UTF-8"), "ISO-8859-1");
    }

    #! Returns a hash key for bytes that can include a NUL
    private static string getKey(string bytes) {
        return make_base64_string(bytes);
    }

    private static list<string> normalizeStringList(auto value) {
        list<string> rv = ();
        if (value.typeCode() != NT_LIST) {
            return rv;
        }
        foreach auto item in (cast<list>(value)) {
            if (item.typeCode() == NT_NOTHING || item.typeCode() == NT_NULL) {
                continue;
            }
            string s = trim(item.toString());
            if (s.val()) {
                rv += s;
            }
        }
        return rv;
    }
}

#! Language-independent factual grounding verifier
/** Verifies that an answer is supported by an authorized source bundle.  The
    LLM is asked to judge claim support semantically in the answer's language,
    while @ref CitationValidator performs deterministic citation-id checks.

    The verifier is generic: callers decide which sources are authoritative,
    which users may see them, and whether lack of sources should fail closed.

    @since QoreLlmUtils 1.0.0
*/
public class GroundedAnswerVerifier {
    private {
        #! Backend used for the verifier round-trip
        LlmBackend backend;
        #! Default verifier options
        hash<auto> options;
    }

    #! Creates a verifier with default options
    /** @param backend LLM backend used for grounding verification
        @param options optional defaults; recognized keys are
            \c min_grounding_score, \c min_citation_coverage,
            \c require_sources, \c require_citations,
            \c required_source_ids, and \c check_bare_citations; the last
            three are described in @ref CitationValidator::validate()
    */
    constructor(LlmBackend backend, *hash<auto> options = NOTHING) {
        self.backend = backend;
        self.options = options ?? {};
    }

    #! Builds a normalized source bundle from strings or source hashes
    /** @param raw_sources list of strings or hashes.  Hash inputs may use
        \c source_id or \c id, \c snippet or \c content, and optional
        \c title, \c uri, \c scope, \c content_hash, and \c metadata.

        @return normalized source bundle
    */
    public static list<hash<LlmSourceRef>> buildSourceBundle(
            list<auto> raw_sources) {
        list<hash<LlmSourceRef>> rv = ();
        int idx = 1;
        foreach auto raw in (raw_sources) {
            string source_id = sprintf("source-%d", idx);
            string title = source_id;
            string snippet;
            *string uri;
            *string scope;
            *string content_hash;
            *hash<auto> metadata;

            if (raw.typeCode() == NT_HASH) {
                hash<auto> h = cast<hash>(raw);
                source_id = normalizeString(h.source_id ?? h.id, source_id);
                title = normalizeString(h.title, source_id);
                snippet = normalizeString(h.snippet ?? h.content ?? h.text, "");
                uri = optionalString(h.uri);
                scope = optionalString(h.scope);
                content_hash = optionalString(h.content_hash);
                if (h.metadata.typeCode() == NT_HASH) {
                    metadata = cast<hash>(h.metadata);
                }
            } else if (raw.typeCode() != NT_NOTHING
                    && raw.typeCode() != NT_NULL) {
                snippet = raw.toString();
            }

            if (!snippet.val()) {
                ++idx;
                continue;
            }

            hash<LlmSourceRef> ref = <LlmSourceRef>{
                "source_id": source_id,
                "title": title,
                "snippet": snippet,
            };
            if (uri.val()) {
                ref.uri = uri;
            }
            if (scope.val()) {
                ref.scope = scope;
            }
            if (content_hash.val()) {
                ref.content_hash = content_hash;
            }
            if (metadata) {
                ref.metadata = metadata;
            }
            rv += ref;
            ++idx;
        }
        return rv;
    }

    #! Verifies an answer against authorized source snippets
    /** The citations are checked with @ref CitationValidator::validate(), also if there are no sources.  Markers that
        name no supplied source are always listed in \c invalid_citations, but the answer fails for them only with
        \c require_citations, so that an answer for which no citations were requested is not refused for a text such
        as <tt>[tool:x]</tt>.  With \c check_bare_citations (default: @ref False), bare markers such as
        <tt>[policy-9]</tt> are checked, too.  Without sources, \c required_source_ids is not checked.

        @param answer answer text to verify
        @param sources authorized source bundle
        @param opts optional per-call settings overriding constructor options

        @return grounding verification result

        @throw LLM-GROUNDING-VERIFIER-ERROR if the LLM response cannot be
            parsed or validated
        @throw INVALID-ENCODING the answer or a source id is not valid in its character encoding
    */
    hash<GroundingVerificationResult> verify(string answer,
            list<hash<LlmSourceRef>> sources, *hash<auto> opts = NOTHING) {
        # the constructor's defaults may be narrowed (ex: hash<string, bool>), and merging other values would throw
        hash<auto!> effective = options;
        if (opts) {
            effective += opts;
        }
        bool require_sources = effective.require_sources ?? False;
        bool require_citations = effective.require_citations ?? False;
        float min_grounding_score = clampScore(
            effective.min_grounding_score ?? 0.7);
        float min_citation_coverage = clampScore(
            effective.min_citation_coverage ?? 0.0);

        hash<CitationValidationResult> citation =
            CitationValidator::validate(answer, sources, {
                "require_citations": require_citations,
                "required_source_ids": effective.required_source_ids,
                "check_bare_citations": effective.check_bare_citations,
            });

        if (!sources) {
            return makeNoSourcesResult(require_sources, require_citations, citation.invalid_citations);
        }

        hash<auto> request = {
            "answer": answer,
            "sources": sources,
            "policy": {
                "min_grounding_score": min_grounding_score,
                "require_citations": require_citations,
                "min_citation_coverage": min_citation_coverage,
            },
        };

        # Grounding verification is a compact structured judgement that does
        # not benefit from extended hidden reasoning; disabling the reasoning
        # budget keeps the (small) output budget available for the JSON
        # verdict.  This matters on "thinking" models (e.g. Gemini 2.5) where
        # reasoning tokens are drawn from the same output budget and can
        # otherwise truncate the response to empty/unparseable JSON.
        # Providers without a reasoning budget ignore the option.
        hash<LlmCompletionResult> llm_result = backend.complete(
            getSystemPrompt(), make_json(request, JGF_ADD_FORMATTING),
            getOutputSchema(),
            <LlmRequestOptions>{"reasoning_token_budget": 0});
        hash<LlmStructuredRepairResult> repaired =
            LlmStructuredRepair::parseJsonObject(llm_result.content);
        if (!repaired.valid) {
            throw "LLM-GROUNDING-VERIFIER-ERROR",
                sprintf("grounding verifier response was not a JSON object: %s",
                    repaired.error_detail ?? repaired.error_code);
        }
        hash<auto> parsed = cast<hash>(repaired.value);

        hash<GroundingVerificationResult> rv =
            normalizeVerification(parsed, citation, min_grounding_score,
                min_citation_coverage);
        rv.raw = parsed;
        rv.usage = llm_result.usage;
        return rv;
    }

    #! Returns the JSON schema requested from structured-output capable backends
    /** A bare JSON Schema object with no top-level \c name (or other dialect
        metadata): such labelling keywords belong on the request wrapper, and
        embedding one makes providers with a stricter OpenAPI Schema subset
        (notably Google Gemini's \c responseSchema) reject the request. */
    static hash<auto> getOutputSchema() {
        return {
            "type": "object",
            "properties": {
                "grounded": {"type": "boolean"},
                "grounding_score": {"type": "number"},
                "supported_claims": {
                    "type": "array",
                    "items": {"type": "string"},
                },
                "unsupported_claims": {
                    "type": "array",
                    "items": {"type": "string"},
                },
                "missing_citations": {
                    "type": "array",
                    "items": {"type": "string"},
                },
                "reason": {"type": "string"},
            },
            "required": ("grounded", "grounding_score",
                "unsupported_claims", "reason"),
        };
    }

    private static string getSystemPrompt() {
        return "You are a factual grounding verifier. Verify the answer "
            "against the supplied source snippets, regardless of the answer "
            "language. Do not use outside knowledge. A claim is supported "
            "only when it is directly stated by the supplied sources or is a "
            "minor paraphrase of them. Identify unsupported factual claims. "
            "If the answer contains no factual claims, mark it grounded. "
            "Return only the requested JSON object.";
    }

    private static hash<GroundingVerificationResult> makeNoSourcesResult(
            bool require_sources, bool require_citations, list<string> invalid_citations) {
        bool pass = !require_sources && !(require_citations && invalid_citations);
        list<string> unsupported = require_sources
            ? ("no authorized sources were supplied",) : ();
        return <GroundingVerificationResult>{
            "passed": pass,
            "grounding_score": require_sources ? 0.0 : 1.0,
            "supported_claims": (),
            "unsupported_claims": unsupported,
            "missing_citations": require_sources
                ? ("source-required",) : (),
            "invalid_citations": invalid_citations,
            "citation_coverage": require_sources ? 0.0 : 1.0,
            "requires_regeneration": !pass,
            "reason": require_sources
                ? "authorized sources are required but none were supplied"
                : (pass ? "no sources supplied and source-required mode is disabled"
                    : "the answer cites sources that were not supplied"),
        };
    }

    private static hash<GroundingVerificationResult> normalizeVerification(
            hash<auto> parsed, hash<CitationValidationResult> citation,
            float min_grounding_score, float min_citation_coverage) {
        float grounding_score = clampScore(parsed.grounding_score);
        list<string> unsupported =
            normalizeStringList(parsed.unsupported_claims);
        list<string> supported =
            normalizeStringList(parsed.supported_claims);
        list<string> missing = citation.missing_citations
            + normalizeStringList(parsed.missing_citations);
        float citation_coverage = citation.citation_coverage;
        bool pass = parsed.grounded.toBool()
            && grounding_score >= min_grounding_score
            && citation_coverage >= min_citation_coverage
            && !unsupported
            && !missing
            && citation.passed;

        return <GroundingVerificationResult>{
            "passed": pass,
            "grounding_score": grounding_score,
            "supported_claims": supported,
            "unsupported_claims": unsupported,
            "missing_citations": missing,
            "invalid_citations": citation.invalid_citations,
            "citation_coverage": citation_coverage,
            "requires_regeneration": !pass,
            "reason": normalizeString(parsed.reason, ""),
        };
    }

    private static list<string> normalizeStringList(auto value) {
        list<string> rv = ();
        if (value.typeCode() != NT_LIST) {
            return rv;
        }
        foreach auto item in (cast<list>(value)) {
            if (item.typeCode() == NT_NOTHING || item.typeCode() == NT_NULL) {
                continue;
            }
            string s = trim(item.toString());
            if (s.val()) {
                rv += s;
            }
        }
        return rv;
    }

    private static string normalizeString(auto value, string default_value) {
        if (value.typeCode() == NT_NOTHING || value.typeCode() == NT_NULL) {
            return default_value;
        }
        string s = trim(value.toString());
        return s.val() ? s : default_value;
    }

    private static *string optionalString(auto value) {
        if (value.typeCode() == NT_NOTHING || value.typeCode() == NT_NULL) {
            return NOTHING;
        }
        string s = trim(value.toString());
        return s.val() ? s : NOTHING;
    }

    private static float clampScore(auto value) {
        float score = 0.0;
        if (value.typeCode() != NT_NOTHING && value.typeCode() != NT_NULL) {
            score = value.toFloat();
        }
        if (score < 0.0) {
            return 0.0;
        }
        if (score > 1.0) {
            return 1.0;
        }
        return score;
    }
}

} # namespace QoreLlmUtils
