#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of HttpServerUtilMaskNoJit.qtest, run without PCRE2 JIT: masks crafted values on which a masking regex took
# quadratic time or exceeded the match limit of PCRE2 without JIT; prints the regex engine, then for each value a line
# "<name>\t<milliseconds>\t<result>", where the result is "ok", "wrong: <result>" or "error: <exception>"

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires HttpServerUtil

# PCRE2's depth limit is enforced by its interpreter and ignored by JIT
string engine;
try {
    engine = (new Regex("(*LIMIT_DEPTH=1)a")).match("a") ? "jit" : "no-match";
} catch () {
    engine = "interpreter";
}
printf("engine %s\n", engine);

# each case: the function, the value and the result expected, or NOTHING if the value is expected unchanged
hash<auto> cases = {
    # the URL-password regex of http_mask_data() scanned past the start of every later URL (#8498)
    "http_mask_data: URL starts without a password end": (\http_mask_data(), strmul("://a:", 256 * 1024) + " @"),
    "http_mask_data: URL starts with a quote in the user part": (\http_mask_data(),
        strmul("://'a:", 256 * 1024) + " @"),
    # the parameter regex of http_mask_url() scanned past the start of every later parameter (#8485)
    "http_mask_url: parameter starts": (\http_mask_url(), strmul("?", 256 * 1024) + "=&", "?<masked>&"),
    "http_mask_url: parameter starts with names": (\http_mask_url(), strmul("?a", 128 * 1024) + "=&", "?<masked>&"),
    "http_mask_url: user information starts": (\http_mask_url(), strmul("//a", 128 * 1024) + " @"),
    # a value of some MB exceeded the match limit of PCRE2 without JIT (#8485)
    "http_mask_url: a value of 8 MB": (\http_mask_url(), "/a?b=" + strmul("x", 8 * 1024 * 1024), "/a?b=<masked>"),
};

foreach hash<auto> i in (cases.pairIterator()) {
    code func = i.value[0];
    string value = i.value[1];
    string expected = i.value[2] ?? value;
    date start = now_us();
    string result;
    try {
        string rv = func(value);
        result = rv == expected ? "ok" : sprintf("wrong: %y", rv.substr(0, 60));
    } catch (hash<ExceptionInfo> ex) {
        result = sprintf("error: %s: %s", ex.err, ex.desc);
    }
    printf("%s\t%d\t%s\n", i.key, (now_us() - start).durationMilliseconds(), result);
}
