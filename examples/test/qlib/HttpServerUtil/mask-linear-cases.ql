# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The values on which a pass of http_mask_data() can take time quadratic in their size if a scan is repeated from
# each start in a run (qore#9192), shared by HttpServerUtilMaskCorpus.qtest (with PCRE2 JIT) and mask-no-jit.q
# (without it); each is about 1 MB, except the values of many distinct names, which are checked with
# http_is_sensitive_key() each, at 256 KB

#! returns the most microseconds that masking a value of mask_linear_cases() may take, given the time of the baseline
/** The slowest value ("query parameter starts") takes about 22 times the baseline, with and without PCRE2 JIT, so
    the bound leaves about 7 times that; "XML pair starts" took 76 times the baseline while the start tag was scanned
    up to 512 characters from each name, and takes 14 times it now.  On a loaded machine a run can be slower than the
    baseline measured before it, so mask_linear_time() measures the baseline again before it times a value a second
    time.  A quadratic pass took 55 seconds or more on such a value
*/
int sub mask_linear_bound(int baseline_us) {
    return 2000000 + 150 * baseline_us;
}

#! returns the microseconds taken to mask a value, the faster of two runs if the first exceeds the bound
/** When the first run exceeds the bound, the machine can be loaded: the baseline is measured again, the bound is
    raised to the one of the slower baseline, and the value is masked again; a quadratic pass exceeds the bound in both

    @param value the value to mask
    @param bound the bound of the time, given and returned
    @param rv the masked value, returned
*/
int sub mask_linear_time(string value, reference<int> bound, reference<string> rv) {
    int best;
    for (int i = 0; i < 2; ++i) {
        if (i) {
            date start = now_us();
            http_mask_data(mask_linear_baseline());
            int baseline_us = (now_us() - start).durationMicroseconds();
            bound = max(bound, mask_linear_bound(baseline_us));
        }
        date start = now_us();
        rv = http_mask_data(value);
        int us = (now_us() - start).durationMicroseconds();
        if (!i || us < best) {
            best = us;
        }
        if (best < bound) {
            break;
        }
    }
    return best;
}

#! returns a text of about the given size without anything to mask, which a masking time is compared with
string sub mask_linear_baseline(int size = 1024 * 1024) {
    return strmul("abcdefgh ", size / 9);
}

#! returns the values to mask, keyed by a description
hash<string, string> sub mask_linear_cases() {
    string names;
    string token_names;
    for (int i = 0; i < 20000; ++i) {
        names += sprintf("k%d=v ", i);
        token_names += sprintf("token%d=v&", i);
    }
    return {
        # URL parameters: a URL start in the run of an earlier URL was scanned to the end of the run again
        "URL starts without a parameter": strmul("http://", 256 * 1024),
        "URLs ending in a comma": strmul("https://h/x,", 128 * 1024),
        "URLs ending in a semicolon": strmul("https://h/x;", 128 * 1024),
        "URLs with an empty query": strmul("a://b?", 192 * 1024),
        "URL and a long run": "x://" + strmul("a", 1024 * 1024),
        # URL user information and datasources
        "URL user information starts": strmul("x://u:p", 160 * 1024),
        "URL user information with a quote": strmul("x://u'p:", 128 * 1024),
        "network-path references": strmul("//u", 384 * 1024),
        "datasource starts": strmul("a:b/", 256 * 1024),
        "datasource starts without a slash": strmul("a:!", 384 * 1024),
        # PEM private keys
        "PEM key starts": strmul("-----BEGIN PRIVATE KEY-----", 40 * 1024),
        "PEM key starts without an end": strmul("-----BEGIN RSA PRIVATE KEY-----x", 32 * 1024),
        "PEM begin line and a long run": "-----BEGIN " + strmul("A", 1024 * 1024),
        "PEM begin lines": strmul("-----BEGIN A", 96 * 1024),
        # authorization schemes
        "Bearer starts": strmul("Bearer ", 160 * 1024),
        "token starts": strmul("token x ", 128 * 1024),
        "Basic and tabs": strmul("Basic \t", 128 * 1024),
        "Digest starts": strmul("Digest a", 128 * 1024),
        "Digest and a long run": "digest " + strmul("a", 1024 * 1024),
        "AWS and a long run": "AWS " + strmul("A", 1024 * 1024),
        "AWS key starts": strmul("AWS AAAAAAAAAAAAAAAAAAAA", 40 * 1024),
        "Signature starts": strmul("Signature keyId", 64 * 1024),
        # sensitive names and their values
        "name= starts": strmul("password=", 128 * 1024),
        "name: starts": strmul("password: ", 96 * 1024),
        "name and white space starts": strmul("password ", 128 * 1024),
        "name and tab starts": strmul("password\t", 128 * 1024),
        "pass and newline starts": strmul("pass\n", 192 * 1024),
        "pass word starts": strmul("pass word ", 96 * 1024),
        "name and a long run of spaces": "password" + strmul(" ", 1024 * 1024),
        "name= and escaped quotes": "password=" + strmul("\\\"", 512 * 1024),
        "escaped JSON name starts": strmul("\\\"password\\\":", 64 * 1024),
        "names with dots": strmul("a.b-c", 192 * 1024),
        "unterminated quoted values": strmul("k=\"v", 256 * 1024),
        "quoted values with escapes": "password: \"" + strmul("\\\"", 512 * 1024),
        "connection string parameters": strmul(";Password=a ", 96 * 1024),
        "connection string values in braces": strmul(";PWD={a}}", 96 * 1024),
        "connection string values in quotes": strmul(";Password=\"a\"\"", 96 * 1024),
        "quoted values and separators": strmul("password=\"a\", ", 80 * 1024),
        "quoted value and a long name": "password=\"a\", " + strmul("b", 1024 * 1024),
        "quoted values and closing brackets": "password=\"a\"" + strmul("} ", 512 * 1024),
        "many distinct names": names,
        "many distinct sensitive names": token_names,
        # name/value pairs
        "XML pair starts": strmul("name=\"password\" ", 64 * 1024),
        "XML element pair starts": strmul("<param name=\"password\" ", 48 * 1024),
        "XML pair starts with single quotes": strmul("name='", 192 * 1024),
        "list pair starts": strmul("[\"password\", ", 80 * 1024),
        "serialized pair starts": strmul("{\"key\": \"password\", ", 48 * 1024),
        "serialized values before a name": strmul("{\"value\": \"value: ", 64 * 1024),
        "serialized values without quotes before a name": strmul("{\"data\": value=", 64 * 1024),
        "XML values before a name": strmul("<p value=\"value=", 64 * 1024),
        "XML element text starts": strmul("<p name=\"password\">a<", 48 * 1024),
        "XML element text over lines": strmul("<p name=\"password\">\na\n<", 48 * 1024),
        "XML attribute values over lines": strmul("<p name=\"password\" value=\"a\n", 48 * 1024),
        "list starts": strmul("[ ", 512 * 1024),
        # credentials of a known shape
        "JWT starts": strmul("eyJ-", 256 * 1024),
        "JWT header and a long run": "eyJ" + strmul("a", 1024 * 1024),
        "JWT headers": strmul("eyJa.", 192 * 1024),
        "API key prefixes": strmul("sk-", 320 * 1024),
        "API key prefix and a long run": "sk-" + strmul("a", 1024 * 1024),
        "AWS key ID starts": strmul("AKIA", 256 * 1024),
        "credential phrases": strmul("key is ", 144 * 1024),
        "credential phrase and a long run": "secret " + strmul("a", 1024 * 1024),
        "credential phrases and colons": strmul("api key: a ", 96 * 1024),
        "JWE headers": strmul("eyJa.b.c.", 128 * 1024),
        "JWE header and long parts": "eyJa." + strmul("a", 256 * 1024) + "." + strmul("b", 256 * 1024) + "."
            + strmul("c", 256 * 1024),
        "webhook and app token prefixes": strmul("whsec_xapp-", 96 * 1024),
        "credential states": strmul("token expired ", 80 * 1024),
        "credential states and colons": strmul("client secret is wrong: a ", 40 * 1024),
        "keys without a qualifier": strmul("key id1234567 ", 80 * 1024),
        # multipart values
        "multipart header lines": strmul("Content-Disposition: x\n", 48 * 1024),
        "multipart parts": strmul("Content-Disposition: x\n\n--b\n", 40 * 1024),
        "multipart header and many newlines": "Content-Disposition: x" + strmul("\n", 1024 * 1024),
        # query parameters
        "query parameter starts": strmul("?a=", 384 * 1024),
        # encoded pairs of a form-encoded text (a name scanned from each start to a white space was quadratic)
        "encoded pair starts": strmul("x,", 384 * 1024) + " a%3D=1",
        "encoded pair name starts": strmul("a%", 384 * 1024) + " =1",
        "encoded pair value starts": "a=" + strmul("b(", 384 * 1024) + "%",
        "encoded pairs": strmul("a=b+c&", 160 * 1024),
        "distinct encoded pairs": (map sprintf("k%d=v%%20%d", $1, $1), xrange(64 * 1024)).join("&"),
        # encoded names without a value, closing brackets in names and values, and the starts after an angle bracket,
        # a fragment and a backslash
        "encoded names without a value": strmul("a%41&", 200 * 1024),
        "distinct encoded names without a value": (map sprintf("k%d%%20", $1), xrange(96 * 1024)).join("&"),
        "closing brackets in a value": "a=%41" + strmul("]", 1024 * 1024) + "&",
        "closing brackets in a name": "a%41" + strmul(")", 1024 * 1024) + " ",
        "closing brackets in values": strmul("a=%41]]b", 128 * 1024),
        "encoded pairs after angle brackets": strmul("<a=%41>", 144 * 1024),
        "encoded pairs after a fragment": strmul("#a=%41", 168 * 1024),
        "encoded pairs after backslashes": strmul("\\n%41", 200 * 1024),
        "empty names": strmul("&=%41", 200 * 1024),
        "quoted encoded values": strmul("n=\"%41\" ", 128 * 1024),
        # large base64url token ending in "=" (qore#9637: camelCase word splitting on huge keys)
        "base64url token ending in =": strmul("AbCdEfGh", 128 * 1024) + "==",
    };
}
