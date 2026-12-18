#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of HttpServerUtilMaskNoJit.qtest, run without PCRE2 JIT: masks crafted values on which a masking regex took
# quadratic time or exceeded the match limit of PCRE2 without JIT; prints the regex engine, then for each value a line
# "<name>\t<milliseconds>\t<result>", where the result is "ok", "wrong: <result>" or "error: <exception>"; then the
# time of a text without anything to mask ("baseline\t<microseconds>") and, for each value of mask-linear-cases.ql, a
# line "linear: <name>\t<microseconds>\t<result>\t<bound>", where the result is "ok" or "refused" (the value was not
# masked) and the bound is that of mask_linear_time()

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires HttpServerUtil

%include mask-linear-cases.ql

# PCRE2's depth limit is enforced by its interpreter and ignored by JIT
string engine;
try {
    engine = (new Regex("(*LIMIT_DEPTH=1)a")).match("a") ? "jit" : "no-match";
} catch () {
    engine = "interpreter";
}
printf("engine %s\n", engine);

# returns a line for each number below count, made with the format
string sub lines(string fmt, int count) {
    string rv;
    for (int i = 0; i < count; ++i) {
        rv += sprintf(fmt, i);
    }
    return rv;
}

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
    # the value shapes and names of http_mask_data() (qore#9192)
    "http_mask_data: names without a separator": (\http_mask_data(), strmul("a.", 1024 * 1024)),
    "http_mask_data: datasource starts without an @": (\http_mask_data(), strmul("a:b/", 256 * 1024)),
    "http_mask_data: token user information starts": (\http_mask_data(), strmul("//a", 128 * 1024) + " @"),
    "http_mask_data: a private key without an end line": (\http_mask_data(),
        "-----BEGIN PRIVATE KEY-----" + strmul("a-", 1024 * 1024), "-----BEGIN PRIVATE KEY-----<masked>"),
    "http_mask_data: a multipart value of many lines": (\http_mask_data(),
        "Content-Disposition: form-data\r\n\r\n" + strmul("a\r\n", 512 * 1024),
        "Content-Disposition: form-data\r\n\r\n<masked>"),
    "http_mask_data: URL parameters": (\http_mask_data(), "https://h/?a=b" + strmul("&a=b", 256 * 1024),
        "https://h/?a=<masked>" + strmul("&a=<masked>", 256 * 1024)),
    "http_mask_data: multipart header starts": (\http_mask_data(), strmul("Content-Disposition: ", 64 * 1024)),
    "http_mask_data: XML pair starts": (\http_mask_data(), strmul("<a name=\"password\" ", 64 * 1024)),
    "http_mask_data: many sensitive names": (\http_mask_data(),
        lines("token%d: x\n", 20000), lines("token%d: <masked>...\n", 20000)),
    "http_mask_data: many sensitive pair names": (\http_mask_data(),
        lines("[\"token%d\", \"x\"]\n", 20000), lines("[\"token%d\", <masked>...]\n", 20000)),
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

# the values of the passes of http_mask_data() that could take quadratic time (qore#9192), with the time of a text of
# the same size without anything to mask, the fastest of three runs; a value is masked again when it exceeds the
# bound, and its faster time is given
{
    string baseline_text = mask_linear_baseline();
    int baseline = 0;
    for (int i = 0; i < 3; ++i) {
        date start = now_us();
        http_mask_data(baseline_text);
        int us = (now_us() - start).durationMicroseconds();
        if (!i || us < baseline) {
            baseline = us;
        }
    }
    printf("baseline\t%d\n", baseline);
    foreach hash<auto> i in (mask_linear_cases().pairIterator()) {
        string rv;
        int bound = mask_linear_bound(baseline);
        int us = mask_linear_time(i.value, \bound, \rv);
        printf("linear: %s\t%d\t%s\t%d\n", i.key, us, rv =~ /^<masked: string of/ ? "refused" : "ok", bound);
    }
}
