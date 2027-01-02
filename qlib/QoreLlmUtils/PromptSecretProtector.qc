# -*- mode: qore; indent-tabs-mode: nil -*-

/*  PromptSecretProtector.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see PromptSecretProtector
public namespace QoreLlmUtils {

#! Options for @ref PromptSecretProtector
public hashdecl PromptSecretProtectionOptions {
    #! Prefix used in generated placeholder names; default \c "credential"
    string placeholder_prefix = "credential";
    #! Text used when redacting placeholders; default \c "<redacted>"
    string redaction_text = "<redacted>";
    #! Minimum length for detected credential values; default 8
    int min_value_length = 8;
    #! Optional description inserted into the generated LLM system context
    *string operation_description;
}

#! Generic prompt-secret placeholder utilities for LLM applications
/** This class keeps raw user-supplied credentials out of model-visible
    prompts while preserving enough placeholder information for a tool-calling
    agent to place values into the correct tool arguments.  It deliberately
    does not decide whether a request is authorized or operational; callers
    must make that policy decision before calling @ref protectText().
*/
public class PromptSecretProtector {
    public {
        const DefaultPlaceholderPrefix = "credential";
        const DefaultRedactionText = "<redacted>";
    }

    private {
        #! Versioned machine contract returned by buildSystemContext()
        const SystemContextContractId =
            "qore.llm.protected_values.v1";
        #! Maximum unique values protected in one request
        const MaxProtectedCandidates = 64;
        #! The most bytes (in UTF-8) of protected values that one regular expression looks for at a time
        /** PCRE2 limits the size of a compiled pattern (to 64 KiB by default), which an escaped literal value of N
            bytes takes up to about 2N of; a longer value is looked for on its own, as literal text
        */
        const MaxAlternationBytes = 16384;

        #! Exact canonical machine keys whose values are sensitive
        /** These are protocol identifiers, not natural-language aliases.
            Matching is deliberately case- and separator-sensitive so
            translated words, cognates, and user-defined labels remain opaque.
        */
        const SensitiveMachineKeys = {
            "api-key": True,
            "api_key": True,
            "apikey": True,
            "access-token": True,
            "access_token": True,
            "bearer-token": True,
            "bearer_token": True,
            "refresh-token": True,
            "refresh_token": True,
            "token": True,
            "pass": True,
            "password": True,
            "passphrase": True,
            "authorization": True,
            "credential": True,
            "client-secret": True,
            "client_secret": True,
            "secret": True,
            "private-key": True,
            "private_key": True,
            "sensitive": True,
            "sensitive-data": True,
            "sensitive_data": True,
            "svalue": True,
        };

        #! The keys of @ref SensitiveMachineKeys as a regular expression alternation of the escaped keys
        const SensitiveMachineKeyPattern = join("|", map $1.regexEscape(), keys SensitiveMachineKeys);

        #! What follows a placeholder that is a whole value: punctuation, and then white space or the text's end
        const ProtectedValueEnd = "[.!?)\\]]*(?=\\s|$)";

        #! A value that is a placeholder with the default prefix already, with the same quote on both sides or none
        const ProtectedValuePattern = "(?:\"<credential-[0-9]+>\"|'<credential-[0-9]+>'|<credential-[0-9]+>)"
            + ProtectedValueEnd;
    }

    #! Replace credential-like values in \a input with request-local placeholders
    /** @param input prompt text to mutate in place
        @param options optional placeholder and redaction configuration

        @return a placeholder hash mapping placeholder strings to raw values,
            or @ref nothing when no credential-like values were found

        @throw LLM-SECRET-PROTECTION-ERROR when one request contains more
            unique protected values than the bounded placeholder contract, or
            when \a input cannot be scanned (for example because it is not
            valid in its encoding); the exception never holds any part of
            \a input, and \a input is left unchanged

        @par Language-independent input forms
        Any Unicode label can mark a protected value with the structural
        <tt>:=</tt> delimiter, for example \c contraseña:=valor or
        \c 認証情報:="値".  Values assigned to exact canonical sensitive
        machine keys and URI userinfo passwords are also protected.  Natural
        language words are never classified as sensitive.

        A value that is a placeholder with the default prefix already, as in
        <tt>password=\<credential-1\> and restart</tt>, ends with it: the text
        behind it is not looked at as part of the value.  A placeholder with
        another prefix is protected like any other value.

        @note \a input keeps its encoding, and its bytes outside the protected values are not changed.  Each
            occurrence of a protected value is replaced, in a single scan of the text in which a longer value is
            looked for before a shorter one, so a value that holds another one is replaced whole; where two
            values overlap in the text without either holding the other, only one of them is replaced there, and
            the rest of the other one is left in the text
    */
    static *hash<auto> protectText(reference<string> input,
            *hash<PromptSecretProtectionOptions> options) {
        int min_value_length = options.min_value_length ?? 8;
        if (min_value_length < 1) {
            min_value_length = 1;
        }
        string prefix = normalizePlaceholderPrefix(
            options.placeholder_prefix ?? DefaultPlaceholderPrefix);
        string safe_input = input;
        hash<auto!> secrets = {};
        try {
            # collectProtectedCandidates() returns each value once
            list<string> candidates =
                collectProtectedCandidates(input, min_value_length);
            if (!candidates) {
                return NOTHING;
            }

            # placeholders are numbered in the order that the values were found in
            int idx = 0;
            foreach string secret in (candidates) {
                string placeholder;
                do {
                    placeholder = sprintf("<%s-%d>", prefix, ++idx);
                } while (input.find(placeholder) >= 0 || secrets{placeholder});
                secrets{placeholder} = secret;
            }
            # values are replaced longest first, so that no part of a value that holds another one remains, and
            # in one pass, so that no value is found in a placeholder already put in its place (qore#9273)
            safe_input = replaceEach(safe_input, sortByValueLength(secrets));
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "LLM-SECRET-PROTECTION-ERROR") {
                rethrow;
            }
            # an exception raised while scanning can quote the text that it was raised for (qore#9273): it is not
            # passed on, and only its error code is reported
            throw "LLM-SECRET-PROTECTION-ERROR", make_json({
                "contract_id": SystemContextContractId,
                "constraint": "scannable_input",
                "error": ex.err,
            });
        }

        if (!secrets) {
            return NOTHING;
        }

        input = safe_input;
        return secrets;
    }

    #! Build an LLM system message explaining request-local placeholders
    /** @param placeholders placeholder map returned by @ref protectText()
        @param options optional placeholder and system-context configuration

        @return system-context text safe to send to an LLM
    */
    static string buildSystemContext(hash<auto> placeholders,
            *hash<PromptSecretProtectionOptions> options) {
        list<string> names = keys placeholders;
        names = sort(names, int sub (string a, string b) {
            return a <=> b;
        });
        return make_json({
            "contract_id": SystemContextContractId,
            "placeholders": names,
            "operation_description":
                options.operation_description ?? "current_operation",
            "value_semantics": "opaque_sensitive_value",
            "allowed_use": "exact_execution_argument",
            "restore_boundary": "application_execution",
            "forbidden_uses": (
                "print",
                "reveal",
                "summarize",
                "transform",
                "persist",
                "request_reentry",
            ),
        }, JGF_ADD_FORMATTING);
    }

    #! Restore request-local placeholders in a value before tool execution
    /** @param value scalar or nested value that may contain placeholder tokens
        @param placeholders placeholder map returned by @ref protectText()

        @return a copy of \a value with placeholders replaced by raw values
    */
    static auto restorePlaceholders(auto value, *hash<auto> placeholders) {
        return replacePlaceholders(value, placeholders, False, NOTHING);
    }

    #! Redact request-local placeholders in a value before logging or display
    /** @param value scalar or nested value that may contain placeholder tokens
        @param placeholders placeholder map returned by @ref protectText()
        @param redaction_text optional text used in place of placeholder tokens

        @return a copy of \a value with placeholders redacted; a string that
            cannot be processed (one that is not valid in its encoding, or
            whose encoding cannot hold the redaction text) is replaced by the
            redaction text as a whole
    */
    static auto redactPlaceholders(auto value, *hash<auto> placeholders,
            *string redaction_text) {
        return replacePlaceholders(value, placeholders, True, redaction_text);
    }

    #! Redact request-local placeholders and their protected raw values
    /** Use this for data that may have crossed an execution boundary where
        placeholders were restored.  It first redacts placeholder tokens and
        then redacts any raw values from the same placeholder map.

        @param value scalar or nested value that may contain placeholders or
            restored raw protected values
        @param placeholders placeholder map returned by @ref protectText()
        @param redaction_text optional text used in place of protected values

        @return a copy of \a value with placeholders and protected raw values
            redacted; a string that cannot be processed (one that is not valid
            in its encoding, or whose encoding cannot hold the redaction text)
            is replaced by the redaction text as a whole
    */
    static auto redactProtectedValues(auto value, *hash<auto> placeholders,
            *string redaction_text) {
        auto rv = redactPlaceholders(value, placeholders, redaction_text);
        if (!placeholders) {
            return rv;
        }
        return replaceProtectedRawValues(rv, placeholders,
            redaction_text ?? DefaultRedactionText);
    }

    #! Return @ref True for an exact canonical sensitive machine key
    /** @param key hash key or option name to inspect without normalization

        @return @ref True only when \a key is an exact closed protocol key; any
            other string, including one that is not valid as a hash key (with
            a NUL character), gives @ref False

        @note Case, separator, translated, and cognate variants are not
            aliases.  Callers with schema metadata should use its explicit
            sensitive flag instead of inferring sensitivity from labels.
    */
    static bool isSensitiveKey(string key) {
        try {
            return SensitiveMachineKeys{key} ?? False;
        } catch () {
            # a string that cannot be looked up as a hash key (one with a NUL character, qore#9273) is none of the
            # closed set's keys; the exception, which quotes it, is not passed on
            return False;
        }
    }

    #! Recursively redact sensitive keyed values and credential phrases
    /** @param value scalar or nested value to redact
        @param redaction_text optional text used in place of sensitive values

        @return a copy of \a value with sensitive values redacted
    */
    static auto redactSensitiveValue(auto value, *string redaction_text) {
        switch (value.typeCode()) {
            case NT_STRING:
                return redactSensitiveString(value, redaction_text);
            case NT_HASH: {
                hash<auto!> rv = {};
                foreach hash<auto> pair in (
                        cast<hash>(value).pairIterator()) {
                    rv{pair.key} = isSensitiveKey(pair.key)
                        ? (redaction_text ?? DefaultRedactionText)
                        : redactSensitiveValue(pair.value, redaction_text);
                }
                return rv;
            }
            case NT_LIST: {
                list<auto> rv = ();
                foreach auto item in (cast<list>(value)) {
                    # as an element, also if it is a list
                    push rv, redactSensitiveValue(item, redaction_text);
                }
                return rv;
            }
        }
        return value;
    }

    #! Redact credential phrases in free-form text
    /** @param value text that may contain credential phrases
        @param redaction_text optional text used in place of sensitive values

        @return redacted text, in the encoding of \a value; when \a value
            cannot be redacted value by value (it has more protected values
            than the placeholder contract allows, it cannot be scanned, for
            example because it is not valid in its encoding, or its encoding
            cannot hold the redaction text), the redaction text alone

        @note This method never raises an exception: it is meant for error
            paths, where an exception would let the unredacted text through
    */
    static string redactSensitiveString(string value, *string redaction_text) {
        string marker = redaction_text ?? DefaultRedactionText;
        try {
            string rv = value;
            *hash<auto> placeholders = protectText(\rv);
            if (placeholders) {
                rv = redactPlaceholders(rv, placeholders, marker);
            }
            return rv;
        } catch () {
            # fail closed: no part of a value that could not be redacted is returned, and no exception, which could
            # quote it, is raised (qore#9273)
            return marker;
        }
    }

    #! Collect exact values protected by structural, language-neutral rules
    private static list<string> collectProtectedCandidates(string input,
            int min_value_length) {
        list<string> rv = ();
        hash<string, bool> seen = {};

        # Any-language explicit protected binding.  The delimiter, rather
        # than the label, carries sensitivity.
        addCandidateMatches(\rv, \seen,
            input =~ x/:=\s*"([^"\r\n]+)"/g, min_value_length);
        addCandidateMatches(\rv, \seen,
            input =~ x/:=\s*'([^'\r\n]+)'/g, min_value_length);
        addCandidateMatches(\rv, \seen,
            regex_extract(input, ":=\\s*(?![\"']|" + ProtectedValuePattern + ")([^\\s,;}\\]]+)", RE_Global),
            min_value_length);

        # Exact canonical machine-key assignments.  Capturing is structural;
        # key classification uses the closed, case-sensitive set above.
        # Only the keys of the set are matched, so that the value of another
        # key cannot take in a protected assignment that follows it (as in
        # "note: password=..." or "x=1 password=..."), and the delimiter
        # before a key is checked behind it, so that no match consumes it
        # (qore#9273).  Each match consumes its value, which keeps a scan
        # linear in the size of the text; a protected value is scanned again
        # for the protected assignments inside it (as in
        # "token=... password=..."), whose values are protected on their own.
        # Each value scanned again is a new candidate no longer than the text,
        # so there are at most MaxProtectedCandidates + 1 scans, and the cost
        # is at most that many times the length of the text.
        list<string> texts = (input,);
        while (texts) {
            string text = shift texts;
            *list<*string> values = regex_extract(text,
                "(?:^|(?<=[\\s,{;]))[\"']?(?:" + SensitiveMachineKeyPattern
                    + ")[\"']?\\s*(?:=|:)\\s*(?:" + ProtectedValuePattern + "|([^,\\r\\n;}]+))", RE_Global);
            foreach *string value in (values) {
                if (value && addCandidate(\rv, \seen, value, min_value_length)) {
                    texts += value;
                }
            }
        }

        # URI userinfo has a standard structural password position.
        addCandidateMatches(\rv, \seen,
            input =~ x/[A-Za-z][A-Za-z0-9+.-]*:\/\/[^:\/?#\s]+:([^@\/?#\s]+)@/g,
            min_value_length);
        return rv;
    }

    #! Replace each value in \a text with its key, in the order of \a pairs, in one pass
    /** @param text the text to replace values in
        @param pairs hashes with \c key (the replacement) and \c value (the value to replace), longest value first;
        empty values are skipped

        @return \a text with every occurrence of each value replaced, in the encoding of \a text, whose bytes
        outside the replaced values are kept as they are; a replacement is never scanned for a later value, so a
        value that occurs in a replacement (such as a placeholder) does not change it

        The values are looked for in groups: as many of the next values as fit in one regular expression
        (@ref MaxAlternationBytes), as an alternation of their escaped text in the order of \a pairs, which finds the
        first value of the group that occurs at the leftmost position in a single scan of each literal segment, and
        a value longer than that on its own, as literal text.  The work is linear in the size of the text and,
        unlike a pass per value over every literal segment, does not grow with the number of values (qore#9273).

        @throw INVALID-ENCODING a value is not valid in its encoding (checked before it is looked for); the callers
        fail closed on it.  Text that is not valid in its encoding is not checked here: protectText() has failed on
        it already when scanning it, and the redaction of raw values passes its result to redactSensitiveString(),
        which fails closed on it
    */
    private static string replaceEach(string text, list<hash<auto>> pairs) {
        # the segments of the text: literal text, which later values are looked for in, and replacements, which
        # they are not
        list<hash<auto>> segments = ({"text": text, "literal": True},);
        int i = 0;
        while (i < pairs.size()) {
            # the next group: the candidate keys of the values (in UTF-8, the encoding of the patterns) and their
            # replacements, and the escaped values in the order of pairs
            hash<string, string> replacements = {};
            list<string> alternatives = ();
            int bytes = 0;
            for (; i < pairs.size(); ++i) {
                string value = string(pairs[i].value);
                if (!value.val()) {
                    continue;
                }
                if (!value.isEncodingValid()) {
                    # no part of the value in the exception
                    throw "INVALID-ENCODING", "a protected value is not valid in its encoding";
                }
                string utf8_value = convert_encoding(value, "UTF-8");
                if (utf8_value.size() > MaxAlternationBytes) {
                    if (alternatives) {
                        # the group before it first
                        break;
                    }
                    segments = replaceLiteral(segments, value, pairs[i].key);
                    continue;
                }
                if (alternatives && (bytes + utf8_value.size()) > MaxAlternationBytes) {
                    break;
                }
                string key = candidateKey(utf8_value);
                # a value given twice (in a caller's map) is replaced by its first key
                if (!exists replacements{key}) {
                    replacements{key} = pairs[i].key;
                    # regex_escape() puts a backslash before a NUL character, which the pattern cannot hold: it
                    # is written as the escape \x00
                    alternatives += replace(regex_escape(utf8_value), "\x00", "x00");
                    bytes += utf8_value.size();
                }
            }
            if (alternatives) {
                segments = replaceAlternation(segments, "(" + join("|", alternatives) + ")", replacements);
            }
        }
        # the result is built in the encoding of the text, so that the bytes of the text outside the replaced values
        # are kept (qore#9273)
        string rv = text.substr(0, 0);
        foreach hash<auto> segment in (segments) {
            rv += segment.text;
        }
        return rv;
    }

    #! Replace every occurrence of \a value in the literal segments of \a segments with \a key
    private static list<hash<auto>> replaceLiteral(list<hash<auto>> segments, string value, string key) {
        int vlen = value.length();
        list<hash<auto>> out = ();
        foreach hash<auto> segment in (segments) {
            if (!segment.literal || segment.text.find(value) < 0) {
                out += segment;
                continue;
            }
            list<string> pieces = split(value, segment.text);
            # split() leaves out an empty piece after a value at the end of the text; it is missing when the
            # pieces and the values between them are shorter than the text (a check of the end of the text
            # alone is wrong for a value that overlaps itself, as "aa" in "aaa")
            int rebuilt = (pieces.size() - 1) * vlen;
            foreach string piece in (pieces) {
                rebuilt += piece.length();
            }
            if (rebuilt < segment.text.length()) {
                pieces += "";
            }
            for (int i = 0; i < pieces.size(); ++i) {
                if (i) {
                    out += {"text": key, "literal": False};
                }
                if (pieces[i].val()) {
                    out += {"text": pieces[i], "literal": True};
                }
            }
        }
        return out;
    }

    #! Replace every match of \a pattern, an alternation of escaped values, in the literal segments of \a segments
    /** @param segments the segments of the text
        @param pattern the alternation of the escaped values of a group, in one capturing group
        @param replacements the replacement of each value of the group, by the candidate key of its UTF-8 text
    */
    private static list<hash<auto>> replaceAlternation(list<hash<auto>> segments, string pattern,
            hash<string, string> replacements) {
        list<hash<auto>> out = ();
        foreach hash<auto> segment in (segments) {
            if (!segment.literal) {
                out += segment;
                continue;
            }
            # the matches and the text before each of them come from one scan each, in the same order; the pieces
            # are in the encoding of the segment
            *list<*string> matches = regex_extract(segment.text, pattern, RE_Global);
            if (!matches) {
                out += segment;
                continue;
            }
            list<string> pieces = segment.text.splitRegex(pattern);
            # there is a piece before each match, and one more after the last one when text follows it
            if (pieces.size() != matches.size() && pieces.size() != (matches.size() + 1)) {
                throw "PROTECTED-VALUE-REPLACE-ERROR", sprintf("%d pieces for %d matches", pieces.size(),
                    matches.size());
            }
            for (int i = 0; i < pieces.size(); ++i) {
                if (pieces[i].val()) {
                    out += {"text": pieces[i], "literal": True};
                }
                if (i < matches.size()) {
                    *string replacement = replacements{candidateKey(convert_encoding(matches[i], "UTF-8"))};
                    if (!exists replacement) {
                        # no part of the match in the exception
                        throw "PROTECTED-VALUE-REPLACE-ERROR", "a match is not one of the values looked for";
                    }
                    out += {"text": replacement, "literal": False};
                }
            }
        }
        return out;
    }

    #! Return the pairs of \a placeholders ordered by the length of their values, longest first
    private static list<hash<auto>> sortByValueLength(hash<auto> placeholders) {
        list<hash<auto>> pairs = ();
        foreach hash<auto> pair in (placeholders.pairIterator()) {
            pairs += pair;
        }
        # stable, so that values of one length keep their order
        return sort_descending_stable(pairs, int sub (hash<auto> l, hash<auto> r) {
            return string(l.value).size() <=> string(r.value).size();
        });
    }

    #! Return a key for \a value that is valid in a hash for every string
    /** A value can hold a NUL character, which a hash key cannot (qore#9273); the base64 encoding of its bytes is
        a valid key for any value, and distinct values of one encoding (all candidates come from one input) have
        distinct keys
    */
    private static string candidateKey(string value) {
        return make_base64_string(value);
    }

    private static addCandidateMatches(reference<list<string>> rv,
            reference<hash<string, bool>> seen, *list<string> matches,
            int min_value_length) {
        foreach string match in (matches ?? ()) {
            addCandidate(\rv, \seen, match, min_value_length);
        }
    }

    #! Add the protected value in \a raw to \a rv; returns @ref True if it is a new candidate
    private static bool addCandidate(reference<list<string>> rv,
            reference<hash<string, bool>> seen, string raw,
            int min_value_length) {
        string candidate = trim(raw);
        if (candidate.length() >= 2) {
            string first = candidate.substr(0, 1);
            string last = candidate.substr(candidate.length() - 1, 1);
            if ((first == "\"" && last == "\"")
                    || (first == "'" && last == "'")) {
                candidate = candidate.substr(1,
                    candidate.length() - 2);
            }
        }
        candidate = trim(candidate);
        if (candidate.length() < min_value_length
                || candidate == DefaultRedactionText
                || candidate =~ /^<credential-[0-9]+>$/
                || seen{candidateKey(candidate)}) {
            return False;
        }
        if (rv.size() >= MaxProtectedCandidates) {
            throw "LLM-SECRET-PROTECTION-ERROR", make_json({
                "contract_id": SystemContextContractId,
                "constraint": "max_protected_values",
                "maximum": MaxProtectedCandidates,
            });
        }
        seen{candidateKey(candidate)} = True;
        rv += candidate;
        return True;
    }

    private static auto replacePlaceholders(auto value,
            *hash<auto> placeholders, bool redact, *string redaction_text) {
        if (!placeholders) {
            return value;
        }

        switch (value.typeCode()) {
            case NT_STRING: {
                string rv = value;
                string marker = redaction_text ?? DefaultRedactionText;
                try {
                    foreach hash<auto> pair in (placeholders.pairIterator()) {
                        rv = replace(rv, pair.key,
                            redact ? marker : string(pair.value));
                    }
                } catch () {
                    if (!redact) {
                        rethrow;
                    }
                    # fail closed: a string that cannot be redacted (one that is not valid in its encoding) is not
                    # shown (qore#9273)
                    return marker;
                }
                return rv;
            }
            case NT_HASH: {
                hash<auto!> rv = {};
                foreach hash<auto> pair in (
                        cast<hash>(value).pairIterator()) {
                    rv{pair.key} = replacePlaceholders(pair.value,
                        placeholders, redact, redaction_text);
                }
                return rv;
            }
            case NT_LIST: {
                list<auto> rv = ();
                foreach auto item in (cast<list>(value)) {
                    # as an element, also if it is a list
                    push rv, replacePlaceholders(item, placeholders, redact,
                        redaction_text);
                }
                return rv;
            }
        }
        return value;
    }

    private static auto replaceProtectedRawValues(auto value,
            hash<auto> placeholders, string marker) {
        switch (value.typeCode()) {
            case NT_STRING: {
                string rv = value;
                try {
                    # longest first, so that no part of a value that holds another one remains (qore#9273)
                    list<hash<auto>> pairs = ();
                    foreach hash<auto> pair in (sortByValueLength(placeholders)) {
                        pairs += {"key": marker, "value": string(pair.value)};
                    }
                    rv = replaceEach(rv, pairs);
                } catch () {
                    # fail closed: a string that cannot be redacted (one that is not valid in its encoding) is not
                    # shown (qore#9273)
                    return marker;
                }
                return redactSensitiveString(rv, marker);
            }
            case NT_HASH: {
                hash<auto!> rv = {};
                foreach hash<auto> pair in (
                        cast<hash>(value).pairIterator()) {
                    rv{pair.key} = isSensitiveKey(pair.key)
                        ? marker
                        : replaceProtectedRawValues(pair.value,
                            placeholders, marker);
                }
                return rv;
            }
            case NT_LIST: {
                list<auto> rv = ();
                foreach auto item in (cast<list>(value)) {
                    # as an element, also if it is a list
                    push rv, replaceProtectedRawValues(item, placeholders,
                        marker);
                }
                return rv;
            }
        }
        return value;
    }

    private static string normalizePlaceholderPrefix(string prefix) {
        string rv = prefix.lwr();
        rv =~ s/[^a-z0-9_-]+/-/g;
        rv =~ s/^-+//;
        rv =~ s/-+$//;
        return rv.val() ? rv : DefaultPlaceholderPrefix;
    }
}

} # namespace QoreLlmUtils
