#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of regex-no-jit.qtest, run without PCRE2 JIT: matches regular expressions on subjects of more than
# 5,000,000 bytes, on which PCRE2's interpreter does not look for the code unit that a match needs and took time
# quadratic in their size (#8508); prints the regex engine, then for each case a line
# "<name>\t<milliseconds>\t<result>", where the result is "ok", "wrong: <result>" or "error: <exception>"

%modern

# PCRE2's depth limit is enforced by its interpreter and ignored by JIT
string engine;
try {
    engine = (new Regex("(*LIMIT_DEPTH=1)a")).match("a") ? "jit" : "no-match";
} catch () {
    engine = "interpreter";
}
printf("engine %s\n", engine);

# the size from which PCRE2's interpreter does not look for the code unit ("@" here) that a match needs
const Cliff = 5000000;
const Fill = Cliff + 500000;
const Pattern = "[A-Za-z][A-Za-z0-9+.-]*://[^:/?#\\s]+:([^@/?#\\s]+)@";

# no "@" at all: each start offset scanned the rest of the subject
string none = "{\"cmd\": \"hi\", \"f\": \"" + strmul("x", Fill) + "\"}";
# an "@" only at the start: the starts after it, from which more than 5,000,000 bytes follow, were all tried
string first = "@ " + strmul("x", Fill);
# many matches, then a long subject without "@": each match of a global match must not look for the "@" again
const Matches = 20000;
string many = strmul("a@ ", Matches) + strmul("x", Fill);
# the cases from here on check results only, as they were linear before #8508 too
# the match is near the end (a subject of "x " pairs: on a run of letters before the URL, each start of PCRE2's
# interpreter scans the run, which only its JIT avoids, at any size)
string last = strmul("x ", Fill / 2) + "https://user:s3cr3t@example.com/x";
# a caseless pattern whose last letter is only in the other case in the subject
string caseless = strmul("y ", Fill / 2) + "ab:Q";

# each case: a closure that returns the result, and the result expected
hash<auto> cases = {
    "=~ without the code unit": (auto sub () { return none.regex(Pattern); }, False),
    "regexExtract without the code unit": (auto sub () { return none.regexExtract(Pattern); }, NOTHING),
    "regexCount without the code unit": (auto sub () { return none.regexCount(Pattern); }, 0),
    "s///g without the code unit": (auto sub () { return regex_subst(none, Pattern, "X", RE_Global) == none; }, True),
    "splitRegex without the code unit": (auto sub () { return none.splitRegex(Pattern).size(); }, 1),
    "regexExtractDetailed without the code unit": (auto sub () { return none.regexExtractDetailed(Pattern); }, NOTHING),
    "RegexMatchIterator without the code unit": (auto sub () {
        int n = 0;
        RegexMatchIterator i(new Regex(Pattern, RE_Global), none);
        while (i.next()) {
            ++n;
        }
        return n;
    }, 0),
    "StringRegexSplitIterator without the code unit": (auto sub () {
        int n = 0;
        StringRegexSplitIterator i(none, Pattern);
        while (i.next()) {
            ++n;
        }
        return n;
    }, 1),
    # one attempt of this pattern on a run of word characters takes time quadratic in its size
    "=~ of a backtracking pattern without the code unit": (auto sub () {
        return strmul("x", Fill).regex("\\w+\\w+@");
    }, False),
    "=~ with the code unit only at the start": (auto sub () { return first.regex(Pattern); }, False),
    "regexCount with the code unit only at the start": (auto sub () { return first.regexCount(Pattern); }, 0),
    "s///g with the code unit only at the start": (auto sub () {
        return regex_subst(first, Pattern, "X", RE_Global) == first;
    }, True),
    "regexCount of many matches before a long tail": (auto sub () { return many.regexCount("[a-z]+@"); }, Matches),
    "regexExtract of many matches before a long tail": (auto sub () {
        return many.regexExtract("([a-z]+)@", RE_Global).size();
    }, Matches),
    "s///g of many matches before a long tail": (auto sub () {
        return regex_subst(many, "[a-z]+@", "", RE_Global).size();
    }, many.size() - 2 * Matches),
    "splitRegex of many matches before a long tail": (auto sub () {
        return many.splitRegex("a@").size();
    }, Matches + 1),
    "RegexMatchIterator of many matches before a long tail": (auto sub () {
        int n = 0;
        RegexMatchIterator i(new Regex("[a-z]+@", RE_Global), many);
        while (i.next()) {
            ++n;
        }
        return n;
    }, Matches),
    "StringRegexSplitIterator of many matches before a long tail": (auto sub () {
        int n = 0;
        StringRegexSplitIterator i(many, "a@");
        while (i.next()) {
            ++n;
        }
        return n;
    }, Matches + 1),
    "regexExtract of a match near the end": (auto sub () { return last.regexExtract(Pattern); }, ("s3cr3t",)),
    "regexExtractDetailed offset of a match near the end": (auto sub () {
        return last.regexExtractDetailed(Pattern)[0].offset;
    }, Fill),
    "=~ of a caseless pattern with the letter in the other case": (auto sub () {
        return caseless =~ /[a-z]+:q/i;
    }, True),
    "=~ of a caseless pattern without the letter": (auto sub () {
        return (strmul("y ", Fill / 2) + "ab:") =~ /[a-z]+:q/i;
    }, False),
    "=~ of a subject that is not valid UTF-8": (auto sub () {
        try {
            return (strmul("x", Fill) + binary_to_string(parse_hex_string("61ff27"), "UTF-8")).regex(Pattern);
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }, "INVALID-ENCODING"),
};

foreach hash<auto> i in (cases.pairIterator()) {
    code func = i.value[0];
    auto expected = i.value[1];
    date start = now_us();
    string result;
    try {
        auto v = func();
        result = v === expected ? "ok" : sprintf("wrong: %y", v);
    } catch (hash<ExceptionInfo> ex) {
        result = sprintf("error: %s: %s", ex.err, ex.desc);
    }
    printf("%s\t%d\t%s\n", i.key, (now_us() - start).durationMilliseconds(), result);
}
