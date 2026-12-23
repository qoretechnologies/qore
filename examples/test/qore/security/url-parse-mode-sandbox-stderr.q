#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child of url-parse-mode-sandbox.qtest (restrictedStderrTest): restricted code reads more unique URLs than the
# record of the mode Warn holds in the mode Warn, and a URL whose host has a newline (a file URL, whose host is not
# refused for it in any mode, qore#9545), with no warning queue set; then
# the host reads one URL in the mode Warn; only the host's warning may be written to the standard error output; the
# restricted code also reads URLs whose percent-decoding fails, in each mode: each raises URL-ENCODING-ERROR, and
# nothing is written for them (the independent review of the qore#8827 fix-up, BL2)

%new-style
%strict-types
%require-types

SandboxManager sm();
# the default policy refuses uncontrolled APIs, which makes the code that the sandbox governs restricted
sm.setUncontrolledApiPolicy(False);
Program pgm(PO_NEW_STYLE);
pgm.setSandboxManager(sm);
pgm.parse("
int sub read_urls(int count) {
    int n = 0;
    for (int i = 0; i < count; ++i) {
        parse_url(sprintf(\"http://flood%d#f\", i), QURL_MODE_WARN);
        ++n;
    }
    parse_url(\"file://a\\nINJECTED#f\", QURL_MODE_WARN);
    return n + 1;
}

int sub read_bad_encodings() {
    int n = 0;
    foreach int mode in ((0, QURL_MODE_COMPAT, QURL_MODE_WARN, QURL_MODE_STRICT)) {
        foreach string url in ((\"http://u:pw@a%ff/\", \"http://u%ff:pw@a/\", \"http://u:pw%ff@a/\")) {
            try {
                parse_url(url, QURL_DECODE | mode);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == \"URL-ENCODING-ERROR\") {
                    ++n;
                }
            }
        }
    }
    return n;
}
", "url-parse-mode-sandbox-stderr");
printf("restricted: %d\n", pgm.callFunction("read_urls", URL_PARSE_WARNING_RECORD_SIZE + 904));
printf("restricted decoding errors: %d\n", pgm.callFunction("read_bad_encodings"));
# the host's own warning is written
parse_url("http://::1:8080/x", QURL_MODE_WARN);
printf("done\n");
