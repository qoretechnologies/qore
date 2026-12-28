# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SensitiveValueForms.qc finds sensitive values in header values, in any of their encodings

/*  SensitiveValueForms.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the DataProvider namespace
public namespace DataProvider {
#! Finds the values of sensitive options in other values, such as the headers of a connection, in any encoding
/** The forms of the sensitive values (the values themselves, their base64, hexadecimal and percent-encoded forms, and
    the credentials of Basic authentication made of them) are built once (collectHeaderRedactionContext()) and then
    searched for in the values to show.

    @note Internal API: used by this module and by the
    @ref connectionproviderintro "ConnectionProvider" module, which redacts the header options of connections with it;
    it only computes from its arguments

    @since %DataProvider 3.64
*/
public class SensitiveValueForms {
    public {
        #! The value shown in place of a redacted header value or header option
        const string RedactedValue = "<redacted>";

        #! Shortest sensitive value (in bytes) matched as a substring inside a header value
        const int MinimumRedactedSecretLength = 4;

        #! The most work that the redaction of the header options of one call (see redactHeaderOptions()) may take
        /** Each header name, value and list element that is checked counts one unit and one per byte of its text,
            the text of its hexadecimal digits without their separators (see headerTextShown()) one unit and one per
            byte, and the search of a text for each long form of the sensitive values that fits in it one per byte of
            the text (the search of the shorter forms is one native pass over the text); whatever the budget does not
            cover is redacted without being looked at.

            The work of a call is bounded by this budget, and, once for each state of the sensitive values of the
            connection, by the building of their forms, which @ref MaximumHeaderRedactionFormBytes bounds
        */
        const int MaximumHeaderRedactionWork = 65536;

        #! The most bytes of the forms of the sensitive values of a connection (see collectHeaderRedactionContext())
        /** The forms are built once for each state of the sensitive values of the connection and kept with it; the
            header options of a connection whose secrets have more forms are redacted as a whole.

            The limit bounds the bytes of the forms, not the memory that they take: each form is kept as the key of a
            hash and in the compiled search, so the forms of a connection take up to about twice the limit (about
            2 MiB), which is freed with the connection or when its sensitive values change
        */
        const int MaximumHeaderRedactionFormBytes = 1048576;

        #! The longest form of a sensitive value that is searched for with the compiled search of the forms
        /** Longer forms are searched for one by one, and only in texts at least as long as they are
        */
        const int MaximumRedactionRegexFormLength = 128;

        #! The most bytes of the pattern of the compiled search of the forms
        /** The forms past it are searched for one by one
        */
        const int MaximumRedactionRegexPatternSize = 32768;
    }

    private:internal {
        #! Names of headers that carry credentials: a name of the first constant or a part of the second
        const string CredentialHeaderPattern = "\\A(?:" + (foldl $1 + "|" + $2, keys HttpCredentialHeaders) + ")\\z|"
            + HttpCredentialHeaderPattern;
    }

    private:internal {
        #! The one-character byte strings of the byte values 0 - 255 (see byteString())
        static list<string> byte_chars = SensitiveValueForms::makeByteChars();

        #! The hexadecimal digit values of the byte values 0 - 255 (-1 for a byte that is not a digit)
        static list<int> hex_val = SensitiveValueForms::makeHexValues();

%ifdef QoreDebug
        #! The bytes of the forms built (see dbgTakeBuildWork())
        static int dbg_build_work = 0;

        #! The work of the checks of values (see dbgTakeOps())
        static int dbg_ops = 0;

        #! The number of builds of the forms that fail with an unexpected error (see dbgSetBuildFault())
        static int dbg_build_fault = 0;

        #! The number of builds of the forms that were started (see dbgTakeBuilds())
        static int dbg_builds = 0;

        #! Serializes the access to the counters above
        static Mutex dbg_lock();
%endif
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Adds to the count of the work of the checks (see dbgTakeOps())
    static addOps(int ops) {
        AutoLock al(dbg_lock);
        dbg_ops += ops;
    }

    #! Returns the work of the checks since the last call, and resets the count
    /** A debug build only, for tests; process-wide, so only trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox
    */
    static int dbgTakeOps() [dom=PROCESS_CONTROL] {
        SensitiveValueForms::dbgCheckCaller("read and reset the operation count of the checks for sensitive values");
        AutoLock al(dbg_lock);
        int rv = dbg_ops;
        dbg_ops = 0;
        return rv;
    }

    #! Returns the bytes of the forms built since the last call, and resets the count
    /** A debug build only, for tests; process-wide, so only trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox
    */
    static int dbgTakeBuildWork() [dom=PROCESS_CONTROL] {
        SensitiveValueForms::dbgCheckCaller("read and reset the build work count of the forms of sensitive values");
        AutoLock al(dbg_lock);
        int rv = dbg_build_work;
        dbg_build_work = 0;
        return rv;
    }

    #! Returns the number of builds of the forms since the last call, and resets the count
    /** A debug build only, for tests; process-wide, so only trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox
    */
    static int dbgTakeBuilds() [dom=PROCESS_CONTROL] {
        SensitiveValueForms::dbgCheckCaller("read and reset the build count of the forms of sensitive values");
        AutoLock al(dbg_lock);
        int rv = dbg_builds;
        dbg_builds = 0;
        return rv;
    }

    #! Makes the given number of next builds of the forms fail with an unexpected error
    /** A debug build only, for tests; process-wide, so only trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox
    */
    static dbgSetBuildFault(int count) [dom=PROCESS_CONTROL] {
        SensitiveValueForms::dbgCheckCaller("set the build fault of the forms of sensitive values");
        AutoLock al(dbg_lock);
        dbg_build_fault = count;
    }

    #! Refuses a caller that may not read or change the process-wide state of tests
    private:internal static dbgCheckCaller(string what) {
        SandboxManager::checkProcessWideRegistration(what);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", sprintf("cannot %s from a context with restricted process control", what);
        }
    }
    #! @endcond
%endif

    #! Returns the names in a value that names headers, such as the one of a \c sensitive_headers option
    /** @param names one text or a list; a text, also one in the list, is one name or several names with commas,
        semicolons or white space between them, and a text that starts with a bracket or a brace is read as the literal
        of a list; @ref nothing has no names

        A name is made of ASCII letters, digits, \c "-", \c "_" and \c ".": other characters that the rules for HTTP
        allow in a name, such as quotes and \c "|", are taken for a sign that the text is written in another way.

        @return the names in lower case

        @throw SENSITIVE-ENTRIES-ERROR a value is not a text, or a text is not a name and has no names that can be read
    */
    static list<string> getHeaderNames(auto names) {
        list<string> rv = ();
        foreach auto elem in (names) {
            if (!exists elem || elem.typeCode() == NT_NULL) {
                continue;
            }
            if (elem.typeCode() != NT_STRING) {
                throw "SENSITIVE-ENTRIES-ERROR", "a value with names of headers is neither a text nor a list of texts";
            }
            string text;
            try {
                text = trim(elem.encoding() == "UTF-8" ? elem : convert_encoding(elem, "UTF-8"));
            } catch () {
                throw "SENSITIVE-ENTRIES-ERROR", "a text with names of headers cannot be read";
            }
            if (!text.isEncodingValid()) {
                throw "SENSITIVE-ENTRIES-ERROR", "a text with names of headers cannot be read";
            }
            if (text !~ /^[\(\[\{]/) {
                list<string> found = SensitiveValueForms::splitHeaderNames(text);
                # with white space in it, the text can still be the name of an entry
                rv += found.size() > 1 ? found + text.lwr() : found;
                continue;
            }
            *list<auto> literal;
            try {
                auto v = parse_to_qore_literal_value(text);
                if (v.typeCode() == NT_LIST) {
                    literal = v;
                }
            } catch () {
                # the error can hold a part of the text; the one below is raised
            }
            if (!exists literal) {
                throw "SENSITIVE-ENTRIES-ERROR", "a text with names of headers cannot be read";
            }
            foreach auto name in (literal) {
                if (name.typeCode() != NT_STRING) {
                    throw "SENSITIVE-ENTRIES-ERROR", "a list with names of headers has a value that is no name";
                }
                rv += SensitiveValueForms::splitHeaderNames(name);
            }
        }
        return rv;
    }

    #! Returns the names in a text that has one or several names of headers, in lower case
    private:internal static list<string> splitHeaderNames(string text) {
        list<string> rv = ();
        foreach string name in ((text =~ x/([^\s,;]+)/g) ?? ()) {
            # not all characters that RFC 9110 section 5.6.2 allows: no header uses the others, but quotes, "|", "&"
            # and "*" can be meant to quote, separate or match names
            if (name !~ /^[._0-9A-Za-z-]+$/) {
                throw "SENSITIVE-ENTRIES-ERROR", "a text with names of headers cannot be read";
            }
            push rv, name.lwr();
        }
        return rv;
    }

    #! Returns @ref True if a header name is considered sensitive for redaction
    /** @param name the header name, matched without regard to case
        @param extra optional set of additional lower-case sensitive header names

        @return @ref True if the name is that of a credential header (see
        @ref Qore::HTTPClient::isCredentialHeader() "HTTPClient::isCredentialHeader()") or in \a extra
    */
    static bool isSensitiveHeader(string name, *hash<string, bool> extra) {
        # by the public constants that define the credential headers, and by bytes like the method: its class is a
        # network class, and this module is loaded also in Programs without network access
        return regex(force_encoding(name, "ISO-8859-1"), CredentialHeaderPattern, RE_Caseless)
            || (extra && extra{name.lwr()});
    }

    #! Returns a byte string: a string in ISO-8859-1 that holds the given bytes, one character per byte
    /** Byte strings compare, search and slice by bytes in constant time per position, and keep \c NUL bytes
    */
    static string byteString(data d) {
        return binary_to_string(binary(d), "ISO-8859-1");
    }

    #! Returns the one-character byte strings of the byte values 0 - 255
    static list<string> makeByteChars() {
        return map binary_to_string(parse_hex_string(sprintf("%02x", $1)), "ISO-8859-1"), xrange(256);
    }

    #! Returns the hexadecimal digit values of the byte values 0 - 255 (-1 for a byte that is not a digit)
    static list<int> makeHexValues() {
        return map ($1 >= 0x30 && $1 <= 0x39)
            ? $1 - 0x30
            : (($1 >= 0x41 && $1 <= 0x46)
                ? $1 - 0x37
                : (($1 >= 0x61 && $1 <= 0x66) ? $1 - 0x57 : -1)), xrange(256);
    }

    #! Returns the bytes of a URL component with each valid \c %HH escape decoded once; never throws
    /** Linear in the size of the component; an invalid escape is kept as it is
    */
    static binary percentDecodeOnce(string s) {
        string bs = byteString(s);
        string out = byteString(binary());
        int n = bs.size();
        int p = 0;
        while (p < n) {
            int q = bs.find("%", p);
            if (q < 0) {
                out += bs.substr(p);
                break;
            }
            if (q > p) {
                out += bs.substr(p, q - p);
            }
            int h0 = q + 1 < n ? hex_val[ord(bs, q + 1)] : -1;
            int h1 = q + 2 < n ? hex_val[ord(bs, q + 2)] : -1;
            if (h0 >= 0 && h1 >= 0) {
                out += byte_chars[(h0 << 4) | h1];
                p = q + 3;
            } else {
                out += byte_chars[0x25];
                p = q + 1;
            }
        }
        return binary(out);
    }

    #! Returns the canonical byte forms of a secret
    /** Returns a hash with \c eight: the distinct single-byte-unit forms (the native bytes, the UTF-8 bytes, and the
        ISO-8859-1 bytes where representable), \c le and \c be: the UTF-16LE and UTF-16BE bytes where the secret
        converts, and \c bom_le and \c bom_be: the same after their byte order mark; never throws
    */
    static hash<auto> canonicalForms(string s) {
        list<binary> eight = ();
        hash<string, bool> seen = {};
        code add = sub (binary b) {
            string k = make_base64_string(b);
            if (!seen{k}) {
                seen{k} = True;
                push eight, b;
            }
        };
        add(binary(s));
        foreach string enc in (("UTF-8", "ISO-8859-1")) {
            if (s.encoding() != enc) {
                try {
                    add(binary(convert_encoding(s, enc)));
                } catch () {
                    # not representable in this encoding
                }
            }
        }
        *binary le;
        *binary be;
        try {
            le = binary(convert_encoding(s, "UTF-16LE"));
            be = binary(convert_encoding(s, "UTF-16BE"));
        } catch () {
            # the native bytes are not valid in their encoding
        }
        return {
            "eight": eight,
            "le": le,
            "be": be,
            # the "UTF-16" output of iconv and Java: the bytes after a byte order mark
            "bom_le": exists le ? <fffe> + le : NOTHING,
            "bom_be": exists be ? <feff> + be : NOTHING,
        };
    }

    #! Returns the canonical byte forms of a secret given as bytes in an unknown encoding (read as ISO-8859-1)
    static hash<auto> canonicalBytesForms(binary b) {
        return SensitiveValueForms::canonicalForms(binary_to_string(b, "ISO-8859-1"));
    }

    #! Charges work to the budget of a redaction; returns @ref False, and takes the last unit, if it does not fit
    static bool chargeRedactionWork(reference<int> budget, reference<int> work, int units) {
        if (units > budget) {
            if (budget > 0) {
                --budget;
                ++work;
            }
            return False;
        }
        budget -= units;
        work += units;
        return True;
    }

    #! Returns @ref True if a text is in the safe set of header redaction
    /** The safe set is the printable ASCII text without the characters and sequences that introduce an escape or an
        encoding: \c '%' (percent escapes), backslash (JSON and other escapes), \c '&' and \c '#' (HTML and XML
        character references), \c '+' (UTF-7 and HTML form spaces), and \c '=' followed by two hexadecimal digits or
        \c '?' (quoted-printable and RFC 2047 encoded words); a \c '=' that starts neither, as in \c "charset=utf-8"
        or a base64 padding, and a \c ';', which ends a character reference only after a \c '&', are in the safe set
    */
    static bool textInSafeSet(string t) {
        return t =~ /^[\x20-\x22\x24\x27-\x2a\x2c-\x5b\x5d-\x7e]*\z/ && t !~ /=([0-9A-Fa-f]{2}|\?)/;
    }

    #! Returns the hexadecimal digits of a text joined without the separators and \c "0x" prefixes of their pairs
    /** Hexadecimal digit pairs with a run of one to three printable ASCII characters that are neither letters nor
        digits between them (as \c '-', \c ':', \c '_', \c '/', \c '|', \c ", ", \c " - " or two spaces), or
        with a \c "0x" or \c "0X" prefix (also with no separator, as in \c "0x4b0x6b"), are the hexadecimal form of
        bytes, which the forms of the sensitive values have without separators and prefixes (see
        collectHeaderRedactionContext())

        @return the text with the prefixes of its pairs and the separators between them removed, or @ref nothing if
        it has neither
    */
    static *string joinedHexText(string u) {
        if (u !~ /0[xX][0-9a-fA-F]{2}|[0-9a-fA-F]{2}[\x20-\x2f\x3a-\x40\x5b-\x60\x7b-\x7e]{1,3}[0-9a-fA-F]{2}/) {
            return;
        }
        string j = u;
        j =~ s/0[xX](?=[0-9a-fA-F]{2})//g;
        j =~ s/(?<=[0-9a-fA-F]{2})[\x20-\x2f\x3a-\x40\x5b-\x60\x7b-\x7e]{1,3}(?=[0-9a-fA-F]{2})//g;
        return j != u ? j : NOTHING;
    }

    #! Returns @ref True if a text equals or holds a form of a sensitive value, or if the budget does not cover its
    #! search (see headerTextShown())
    static bool textHoldsForm(string u, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        string lower = u.lwr();
        if (ctx.eq{lower}) {
            return True;
        }
        if (ctx.re) {
            # one native pass over the text, whose cost per byte grows with the number of forms in the search,
            # which MaximumRedactionRegexPatternSize bounds
            work += u.size();
            if (ctx.re.match(u)) {
                return True;
            }
        }
        # the long forms, in the order of their size: only those that fit in the text are searched for
        foreach string f in (ctx.long) {
            if (f.size() > lower.size()) {
                break;
            }
            if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, lower.size())) {
                return True;
            }
            if (lower.find(f) >= 0) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if a text of a header (a name, or a value or element as text) may be shown
    /** A text is shown only if the budget covers it (one unit and one per byte), and:
        - if the connection has sensitive values: if it is in the safe set (see textInSafeSet()), and if neither it
          nor the text of its hexadecimal digits without their separators (see joinedHexText()) equals or holds a
          form of a sensitive value (see collectHeaderRedactionContext()), compared without regard to case;
        - if the connection has none: if it is printable ASCII without \c '%' and backslash escapes.

        Never throws.
    */
    static bool headerTextShown(string s, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, s.size() + 1)) {
            return False;
        }
        try {
            string u = s.encoding() == "UTF-8" ? s : convert_encoding(s, "UTF-8");
            if (!ctx.secrets) {
                # printable ASCII only, without '%' (0x25) and backslash (0x5c) escapes
                return u =~ /^[\x20-\x24\x26-\x5b\x5d-\x7e]*\z/;
            }
            if (!SensitiveValueForms::textInSafeSet(u)
                    || SensitiveValueForms::textHoldsForm(u, ctx, \budget, \work)) {
                return False;
            }
            # the hexadecimal form of a secret with separators or prefixes between its bytes
            *string joined = SensitiveValueForms::joinedHexText(u);
            if (joined && (!SensitiveValueForms::chargeRedactionWork(\budget, \work, joined.size() + 1)
                    || SensitiveValueForms::textHoldsForm(joined, ctx, \budget, \work))) {
                return False;
            }
            return True;
        } catch () {
            # fail closed
        }
        return False;
    }

    #! Returns @ref True if a header value, or an element of a list value, that is not a list may be shown
    /** \c NOTHING and \c NULL are shown; strings, and booleans, integers, floats and dates by their string form, are
        shown if headerTextShown() shows them; values of any other type (binary, number, hash, list, object, closure,
        reference) are redacted without being looked at.  Never throws.
    */
    static bool headerScalarShown(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return SensitiveValueForms::chargeRedactionWork(\budget, \work, 1);
            case NT_STRING:
                return SensitiveValueForms::headerTextShown(v, ctx, \budget, \work);
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_DATE:
                try {
                    return SensitiveValueForms::headerTextShown(string(v), ctx, \budget, \work);
                } catch () {
                    # fail closed
                }
                return False;
        }
        return False;
    }

    #! Returns @ref True if a header value may be shown: a value that headerScalarShown() shows, or a list of them
    /** A list is not looked into further: a list in a list is redacted with the list.  Never throws.
    */
    static bool headerValueShown(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (v.typeCode() != NT_LIST) {
            return SensitiveValueForms::headerScalarShown(v, ctx, \budget, \work);
        }
        if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, v.size() + 1)) {
            return False;
        }
        # each element pays for itself: the units of the elements were only reserved
        budget += v.size();
        work -= v.size();
        foreach auto elem in (v) {
            if (!SensitiveValueForms::headerScalarShown(elem, ctx, \budget, \work)) {
                return False;
            }
        }
        return True;
    }

    #! Returns the strict percent form of bytes: every byte except ASCII letters, digits and \c "-._~" as \c %HH
    /** @param b the bytes
        @param lower the case of the hexadecimal digits
        @param js leave \c "!*'()" as they are too, as JavaScript's \c encodeURIComponent() does
    */
    static string percentForm(binary b, bool lower = False, bool js = False) {
        string fmt = lower ? "%%%02x" : "%%%02X";
        string rv = "";
        for (int i = 0; i < b.size(); ++i) {
            int c = b[i];
            if ((c >= 0x30 && c <= 0x39) || (c >= 0x41 && c <= 0x5a) || (c >= 0x61 && c <= 0x7a) || c == 0x2d
                    || c == 0x2e || c == 0x5f || c == 0x7e
                    || (js && (c == 0x21 || c == 0x2a || c == 0x27 || c == 0x28 || c == 0x29))) {
                rv += chr(c);
            } else {
                rv += sprintf(fmt, c);
            }
        }
        return rv;
    }

    #! Returns the sensitive values of a connection that the forms for header redaction are built from
    /** A date or number is given by its string form, which its forms are built from, so that two values with the
        same forms are the same (see AbstractConnection::getHeaderRedactionContext()).

        @param sensitive the names of the sensitive options of the connection scheme
        @param opts the options given
        @param self_opts the options of the connection
        @param orig_opts the original options of the connection
        @param urlh the parts of the URL of the connection, as given by parse_url()

        @return a hash with \c secrets: the values of the sensitive options other than \c password, \c passwords:
        the values of the \c password option, \c usernames: the values of the \c username option,
        \c client_ids and \c client_secrets: the values of the \c oauth2_client_id and \c oauth2_client_secret
        options, \c url_username and \c url_password: those of the URL, and \c extra: the values of the
        \c token_api_key_header option; each from the options given, the options of the connection and its
        original options
    */
    static hash<auto> collectHeaderRedactionSources(list<string> sensitive, *hash<auto> opts,
            *hash<auto> self_opts, *hash<auto> orig_opts, *hash<auto> urlh) {
        list<auto> secrets = ();
        list<auto> passwords = ();
        list<auto> client_secrets = ();
        code value = auto sub (auto v) {
            return (v.typeCode() == NT_DATE || v.typeCode() == NT_NUMBER) ? string(v) : v;
        };
        foreach string k in (sensitive) {
            foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
                if (!exists src{k}) {
                    continue;
                }
                if (k == "password") {
                    push passwords, value(src{k});
                } else {
                    push secrets, value(src{k});
                    if (k == "oauth2_client_secret") {
                        push client_secrets, value(src{k});
                    }
                }
            }
        }
        list<auto> usernames = ();
        list<auto> client_ids = ();
        list<auto> extra = ();
        foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
            if (exists src.username) {
                push usernames, value(src.username);
            }
            if (exists src.oauth2_client_id) {
                push client_ids, value(src.oauth2_client_id);
            }
            if (exists src.token_api_key_header) {
                push extra, src.token_api_key_header;
            }
            if (exists src.sensitive_headers) {
                extra += SensitiveValueForms::getHeaderNames(src.sensitive_headers);
            }
        }
        return {
            "secrets": secrets,
            "passwords": passwords,
            "usernames": usernames,
            "client_ids": client_ids,
            "client_secrets": client_secrets,
            "url_username": urlh.username,
            "url_password": urlh.password,
            "extra": extra,
        };
    }

    #! Returns the canonical forms of a sensitive value (see canonicalForms()), or @ref nothing for an empty value
    /** A string gives its own forms, binary data the forms of its bytes, and an integer, float, number, boolean or
        date those of its string form; a value of any other type has no forms that can be built: it raises an
        exception, and the header options are then redacted as a whole
    */
    static *hash<auto> headerRedactionSecretForms(auto v) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return;
            case NT_STRING:
                return v.val() ? canonicalForms(v) : NOTHING;
            case NT_BINARY:
                return v.size() ? canonicalBytesForms(v) : NOTHING;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BOOLEAN:
            case NT_DATE:
                return canonicalForms(string(v));
        }
        throw "HEADER-REDACTION-UNSUPPORTED-VALUE", sprintf("a sensitive value of type %y has no forms", v.type());
    }

    #! Builds the forms of the sensitive values of a connection and the search for them in header texts
    /** The forms of each secret are built from each of its byte forms (see canonicalForms(): the native, UTF-8 and
        ISO-8859-1 bytes, and the UTF-16LE and UTF-16BE bytes with and without a byte order mark): the bytes
        themselves, their standard and URL-safe base64 forms without padding, at each alignment (the base64 of the
        bytes after one and two other bytes, and before others, without the characters that depend on them), with
        padding for a secret too short to be searched for in a text, and their hexadecimal form (which a text is
        also compared with without the separators between its bytes, see joinedHexText()); for each password, the
        same forms of \c "user:password" for each pair of a username form and a password form (as the \c Authorization
        header of Basic authentication holds them), from the option and URL values and from the bytes of their
        percent-decoded URL values, and of \c "client_id:client_secret" for the OAuth2 client credentials, also
        percent-encoded; and the base64 forms of the percent and base64 forms of the native, UTF-8 and ISO-8859-1
        bytes.  A text with a byte outside the safe set (see headerTextShown()) is never shown, so the forms that have
        one are not kept.  A form matches a text that equals it; a form of a secret of at least
        @ref MinimumRedactedSecretLength bytes, and of at least as many bytes itself, matches a text that holds it; both
        without regard to case.

        The forms take at most @ref MaximumHeaderRedactionFormBytes bytes: a connection whose secrets have more
        raises an exception, and its header options are redacted as a whole.

        @param sources the sensitive values (see collectHeaderRedactionSources())

        @return a hash with \c secrets: whether the connection has sensitive values, \c eq: the forms in lower case,
        \c re: the compiled search of the shorter forms that are found in a text, \c long: the longer forms that
        are found in a text, in lower case, in the order of their size, and \c extra_headers: the lower-case names
        of the extra sensitive headers
    */
    static hash<auto> collectHeaderRedactionContext(hash<auto> sources) {
%ifdef QoreDebug
        {
            AutoLock al(dbg_lock);
            ++dbg_builds;
            if (dbg_build_fault > 0) {
                --dbg_build_fault;
                throw "HEADER-REDACTION-TEST-BUILD-FAULT", "an unexpected error while the forms are built";
            }
        }
%endif
        hash<string, bool> eq = {};
        hash<string, bool> found = {};
        int form_bytes = 0;
%ifdef QoreDebug
        on_exit {
            AutoLock al(dbg_lock);
            dbg_build_work += form_bytes;
        }
%endif
        code charge = sub (int n) {
            form_bytes += n;
            if (form_bytes > MaximumHeaderRedactionFormBytes) {
                throw "HEADER-REDACTION-FORM-LIMIT", sprintf("the forms of the sensitive values take more than %d "
                    "bytes", MaximumHeaderRedactionFormBytes);
            }
        };
        code add_text = sub (string t, bool sub_ok) {
            # only forms in the safe set can be in a text that is shown
            if (!t.size() || !SensitiveValueForms::textInSafeSet(t)) {
                return;
            }
            string l = t.lwr();
            if (!eq{l}) {
                charge(l.size());
                eq{l} = True;
            }
            if (sub_ok && t.size() >= MinimumRedactedSecretLength) {
                found{l} = True;
            }
        };
        code add_b64 = sub (binary b, bool sub_ok) {
            string padded = make_base64_string(b);
            string unpadded = regex_subst(padded, "=+$", "");
            add_text(unpadded, sub_ok);
            add_text(replace(replace(unpadded, "+", "-"), "/", "_"), sub_ok);
            if (!sub_ok) {
                # a form that is only compared with whole texts: also with its padding, which a text in the safe set
                # can hold
                if (padded != unpadded) {
                    add_text(padded, False);
                    add_text(replace(replace(padded, "+", "-"), "/", "_"), False);
                }
                return;
            }
            # the base64 of the bytes after 0, 1 and 2 other bytes and before others: without the characters that
            # depend on the other bytes (the first 0, 2 or 3 and a last partial one)
            foreach int off in (xrange(3)) {
                binary pb = off ? (off == 1 ? <00> : <0000>) + b : b;
                string enc = regex_subst(make_base64_string(pb), "=+$", "");
                int full = (8 * pb.size()) / 6;
                int start = (0, 2, 3)[off];
                if (full - start >= MinimumRedactedSecretLength) {
                    string t = enc.substr(start, full - start);
                    add_text(t, True);
                    add_text(replace(replace(t, "+", "-"), "/", "_"), True);
                }
            }
        };
        code add_bytes = sub (binary b) {
            if (!b.size()) {
                return;
            }
            bool sub_ok = b.size() >= MinimumRedactedSecretLength;
            charge(b.size());
            add_text(byteString(b), sub_ok);
            add_b64(b, sub_ok);
            # a hexadecimal form with separators between its bytes is compared without them (see joinedHexText())
            add_text(make_hex_string(b), sub_ok);
        };
        code add_canonical = sub (hash<auto> cf) {
            foreach binary b in (cf.eight) {
                add_bytes(b);
                # the base64 forms of the percent and base64 forms of the bytes
                bool sub_ok = b.size() >= MinimumRedactedSecretLength;
                string b64 = make_base64_string(b);
                string unpadded = regex_subst(b64, "=+$", "");
                foreach string t in ((percentForm(b), percentForm(b, True), percentForm(b, False, True), b64, unpadded,
                        replace(replace(unpadded, "+", "-"), "/", "_"))) {
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
            }
            foreach string k in (("le", "be", "bom_le", "bom_be")) {
                if (exists cf{k}) {
                    add_bytes(cf{k});
                }
            }
        };
        # the canonical forms of the distinct values of a list, in their order
        code distinct_forms = list<hash<auto>> sub (list<auto> values) {
            list<hash<auto>> rv = ();
            hash<string, bool> seen = {};
            foreach auto v in (values) {
                *hash<auto> cf = SensitiveValueForms::headerRedactionSecretForms(v);
                if (!cf) {
                    continue;
                }
                string k = make_base64_string(cf.eight[0]);
                if (!seen{k}) {
                    seen{k} = True;
                    push rv, cf;
                }
            }
            return rv;
        };
        # the forms of the URL value of a username or password: the value and its percent-decoded bytes
        code url_values = list<hash<auto>> sub (auto v) {
            if (v.typeCode() != NT_STRING || !v.val()) {
                return ();
            }
            list<hash<auto>> rv = (canonicalForms(v),);
            # the value that a client sends: decoded once, in its own encoding if it is valid UTF-8 and as bytes
            # otherwise
            try {
                string d = decode_url(v);
                if (d.val()) {
                    push rv, canonicalForms(d);
                }
            } catch () {
                push rv, canonicalBytesForms(percentDecodeOnce(v));
            }
            return rv;
        };

        foreach hash<auto> cf in (distinct_forms(sources.secrets)) {
            add_canonical(cf);
        }
        list<hash<auto>> passwords = distinct_forms(sources.passwords) + url_values(sources.url_password);
        foreach hash<auto> cf in (passwords) {
            add_canonical(cf);
        }

        # the Basic credentials "user:password" for each pair of forms of the same unit size
        hash<string, bool> seen_pair = {};
        code add_pair = sub (binary pair) {
            string k = make_base64_string(pair);
            if (!seen_pair{k}) {
                seen_pair{k} = True;
                add_bytes(pair);
            }
        };
        code add_pairs = sub (list<hash<auto>> users, list<hash<auto>> pws, bool pct) {
            foreach hash<auto> u in (users) {
                foreach hash<auto> pw in (pws) {
                    foreach binary ub in (u.eight) {
                        foreach binary pb in (pw.eight) {
                            add_pair(ub + <3a> + pb);
                            if (pct) {
                                # as RFC 6749 section 2.3.1 has them: each percent-encoded
                                add_pair(binary(percentForm(ub) + ":" + percentForm(pb)));
                            }
                        }
                    }
                    if (exists u.le && exists pw.le) {
                        add_pair(u.le + <3a00> + pw.le);
                    }
                    if (exists u.be && exists pw.be) {
                        add_pair(u.be + <003a> + pw.be);
                    }
                }
            }
        };
        if (passwords) {
            add_pairs(distinct_forms(sources.usernames) + url_values(sources.url_username), passwords, False);
        }
        if (sources.client_secrets) {
            add_pairs(distinct_forms(sources.client_ids), distinct_forms(sources.client_secrets), True);
        }

        hash<string, bool> extra_headers = {};
        foreach auto h in (sources.extra) {
            if (h.typeCode() == NT_STRING && h.val()) {
                extra_headers{h.lwr()} = True;
            }
        }

        # the compiled search of the shorter forms, and the longer forms in the order of their size
        list<string> forms = sort(keys found, int sub (string a, string b) { return a.size() <=> b.size(); });
        list<string> in_re = ();
        int pattern_size = 0;
        list<string> long = ();
        foreach string f in (forms) {
            if (f.size() <= MaximumRedactionRegexFormLength
                    && pattern_size + f.size() + 5 <= MaximumRedactionRegexPatternSize) {
                # the forms have no backslash, so \Q...\E quotes them
                push in_re, "\\Q" + f + "\\E";
                pattern_size += f.size() + 5;
            } else {
                push long, f;
            }
        }
        return {
            "secrets": eq.size() > 0,
            "eq": eq,
            "re": in_re ? new Regex(in_re.join("|"), RE_Caseless) : NOTHING,
            "long": long,
            "extra_headers": extra_headers,
        };
    }

    #! Returns the value of a header option to show (see AbstractConnection::redactHeaderOptions())
    static auto redactHeaderOption(auto raw, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (raw.typeCode() == NT_STRING) {
            if (!raw.val()) {
                return raw;
            }
            if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, raw.size() + 1)) {
                return RedactedValue;
            }
            # literal values only: showing an option reads no file or URL of a placeholder and runs no %EVAL=; a text
            # with one raises LITERAL-VALUE-ERROR, and the option is redacted as a whole, as for any error (qore#9695)
            raw = parse_to_qore_literal_value(raw);
        }
        if (raw.typeCode() != NT_HASH) {
            return RedactedValue;
        }
        # the names first: an option whose names cannot all be shown is redacted as a whole
        if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, raw.size() + 1)) {
            return RedactedValue;
        }
        # each name pays for itself: the units of the names were only reserved
        budget += raw.size();
        work -= raw.size();
        foreach string name in (keys raw) {
            if (!SensitiveValueForms::headerTextShown(name, ctx, \budget, \work)) {
                return RedactedValue;
            }
        }
        hash<auto> safe_hdrs = {};
        foreach hash<auto> i in (raw.pairIterator()) {
            if (SensitiveValueForms::isSensitiveHeader(i.key, ctx.extra_headers)
                    || !SensitiveValueForms::headerValueShown(i.value, ctx, \budget, \work)) {
                safe_hdrs{i.key} = RedactedValue;
            } else {
                safe_hdrs{i.key} = i.value;
            }
        }
        return safe_hdrs;
    }

    #! Builds all forms of the sensitive values of a connection for credential-derived header detection (qore#9536)
    /** Unlike collectHeaderRedactionContext(), forms with characters outside the safe set (such as \c '+', \c '%',
        \c '=', or non-ASCII bytes) are kept, and percent-encoded forms are included directly, so that a header value
        carrying a credential in any of those encodings is distinguished from a non-credential header value that was
        redacted only for a character outside the safe set (such as \c "application/vnd.test+json").

        @param sources the sensitive values (see collectHeaderRedactionSources())

        @return a hash with \c secrets, \c eq, \c re, \c long, and \c extra_headers
    */
    static hash<auto> collectCredentialValueContext(hash<auto> sources) {
        hash<string, bool> eq = {};
        hash<string, bool> found = {};
        int form_bytes = 0;
        code charge = sub (int n) {
            form_bytes += n;
            if (form_bytes > MaximumHeaderRedactionFormBytes) {
                throw "HEADER-REDACTION-FORM-LIMIT", sprintf("the forms of the sensitive values take more than %d "
                    "bytes", MaximumHeaderRedactionFormBytes);
            }
        };
        code add_text = sub (string t, bool sub_ok) {
            # Qore hash keys (and HTTP header values) cannot contain NUL bytes (e.g. raw UTF-16 bytes)
            if (!t.size() || t.find("\0") >= 0) {
                return;
            }
            string l = t.lwr();
            if (!eq{l}) {
                charge(l.size());
                eq{l} = True;
            }
            if (sub_ok && t.size() >= MinimumRedactedSecretLength) {
                found{l} = True;
            }
        };
        code add_b64 = sub (binary b, bool sub_ok) {
            string padded = make_base64_string(b);
            string unpadded = regex_subst(padded, "=+$", "");
            add_text(unpadded, sub_ok);
            add_text(replace(replace(unpadded, "+", "-"), "/", "_"), sub_ok);
            if (!sub_ok) {
                if (padded != unpadded) {
                    add_text(padded, False);
                    add_text(replace(replace(padded, "+", "-"), "/", "_"), False);
                }
                return;
            }
            foreach int off in (xrange(3)) {
                binary pb = off ? (off == 1 ? <00> : <0000>) + b : b;
                string enc = regex_subst(make_base64_string(pb), "=+$", "");
                int full = (8 * pb.size()) / 6;
                int start = (0, 2, 3)[off];
                if (full - start >= MinimumRedactedSecretLength) {
                    string t = enc.substr(start, full - start);
                    add_text(t, True);
                    add_text(replace(replace(t, "+", "-"), "/", "_"), True);
                }
            }
        };
        code add_bytes = sub (binary b) {
            if (!b.size()) {
                return;
            }
            bool sub_ok = b.size() >= MinimumRedactedSecretLength;
            charge(b.size());
            add_text(byteString(b), sub_ok);
            add_b64(b, sub_ok);
            add_text(make_hex_string(b), sub_ok);
        };
        code add_canonical = sub (hash<auto> cf) {
            foreach binary b in (cf.eight) {
                add_bytes(b);
                bool sub_ok = b.size() >= MinimumRedactedSecretLength;
                string b64 = make_base64_string(b);
                string unpadded = regex_subst(b64, "=+$", "");
                foreach string t in ((percentForm(b), percentForm(b, True), percentForm(b, False, True))) {
                    add_text(t, sub_ok);
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
                foreach string t in ((b64, unpadded, replace(replace(unpadded, "+", "-"), "/", "_"))) {
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
            }
            foreach string k in (("le", "be", "bom_le", "bom_be")) {
                if (exists cf{k}) {
                    add_bytes(cf{k});
                }
            }
        };
        code distinct_forms = list<hash<auto>> sub (list<auto> values) {
            list<hash<auto>> rv = ();
            hash<string, bool> seen = {};
            foreach auto v in (values) {
                *hash<auto> cf = SensitiveValueForms::headerRedactionSecretForms(v);
                if (!cf) {
                    continue;
                }
                string k = make_base64_string(cf.eight[0]);
                if (!seen{k}) {
                    seen{k} = True;
                    push rv, cf;
                }
            }
            return rv;
        };
        code url_values = list<hash<auto>> sub (auto v) {
            if (v.typeCode() != NT_STRING || !v.val()) {
                return ();
            }
            list<hash<auto>> rv = (canonicalForms(v),);
            try {
                string d = decode_url(v);
                if (d.val()) {
                    push rv, canonicalForms(d);
                }
            } catch () {
                push rv, canonicalBytesForms(percentDecodeOnce(v));
            }
            return rv;
        };

        foreach hash<auto> cf in (distinct_forms(sources.secrets)) {
            add_canonical(cf);
        }
        list<hash<auto>> passwords = distinct_forms(sources.passwords) + url_values(sources.url_password);
        foreach hash<auto> cf in (passwords) {
            add_canonical(cf);
        }

        hash<string, bool> seen_pair = {};
        code add_pair = sub (binary pair) {
            string k = make_base64_string(pair);
            if (!seen_pair{k}) {
                seen_pair{k} = True;
                add_bytes(pair);
            }
        };
        code add_pairs = sub (list<hash<auto>> users, list<hash<auto>> pws, bool pct) {
            foreach hash<auto> u in (users) {
                foreach hash<auto> pw in (pws) {
                    foreach binary ub in (u.eight) {
                        foreach binary pb in (pw.eight) {
                            add_pair(ub + <3a> + pb);
                            if (pct) {
                                add_pair(binary(percentForm(ub) + ":" + percentForm(pb)));
                            }
                        }
                    }
                    if (exists u.le && exists pw.le) {
                        add_pair(u.le + <3a00> + pw.le);
                    }
                    if (exists u.be && exists pw.be) {
                        add_pair(u.be + <003a> + pw.be);
                    }
                }
            }
        };
        if (passwords) {
            add_pairs(distinct_forms(sources.usernames) + url_values(sources.url_username), passwords, False);
        }
        if (sources.client_secrets) {
            add_pairs(distinct_forms(sources.client_ids), distinct_forms(sources.client_secrets), True);
        }

        hash<string, bool> extra_headers = {};
        foreach auto h in (sources.extra) {
            if (h.typeCode() == NT_STRING && h.val()) {
                extra_headers{h.lwr()} = True;
            }
        }

        list<string> forms = sort(keys found, int sub (string a, string b) { return a.size() <=> b.size(); });
        list<string> in_re = ();
        int pattern_size = 0;
        list<string> long = ();
        foreach string f in (forms) {
            # keep any form with a backslash or non-printable-ASCII byte in long so \Q...\E is safe
            if (f =~ /^[\x20-\x5b\x5d-\x7e]+\z/ && f.size() <= MaximumRedactionRegexFormLength
                    && pattern_size + f.size() + 5 <= MaximumRedactionRegexPatternSize) {
                push in_re, "\\Q" + f + "\\E";
                pattern_size += f.size() + 5;
            } else {
                push long, f;
            }
        }
        return {
            "secrets": eq.size() > 0,
            "eq": eq,
            "re": in_re ? new Regex(in_re.join("|"), RE_Caseless) : NOTHING,
            "long": long,
            "extra_headers": extra_headers,
        };
    }

    #! Returns @ref True if a header text holds a form of a sensitive value (fail-closed on budget or encoding errors)
    static bool headerTextHoldsCredential(string s, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, s.size() + 1)) {
            return True;
        }
        try {
            string u = s.encoding() == "UTF-8" ? s : convert_encoding(s, "UTF-8");
            if (SensitiveValueForms::textHoldsForm(u, ctx, \budget, \work)) {
                return True;
            }
            # post-scheme credential (e.g. "Key <short-secret>") for secrets shorter than MinimumRedactedSecretLength
            if (u =~ /^\S+\s+\S/) {
                string cred = regex_subst(u, "^\\S+\\s+", "");
                if (ctx.eq{cred.lwr()}) {
                    return True;
                }
            }
            *string joined = SensitiveValueForms::joinedHexText(u);
            if (joined && (!SensitiveValueForms::chargeRedactionWork(\budget, \work, joined.size() + 1)
                    || SensitiveValueForms::textHoldsForm(joined, ctx, \budget, \work))) {
                return True;
            }
            # percent-decoded form catches any percent-encoding variant (e.g. encode_url(s, True) encoding '~')
            if (u =~ /%[0-9a-fA-F]{2}/) {
                string decoded = SensitiveValueForms::byteString(SensitiveValueForms::percentDecodeOnce(u));
                if (decoded != u && (!SensitiveValueForms::chargeRedactionWork(\budget, \work, decoded.size() + 1)
                        || SensitiveValueForms::textHoldsForm(decoded, ctx, \budget, \work))) {
                    return True;
                }
            }
            return False;
        } catch () {
            # fail closed
        }
        return True;
    }

    #! Returns @ref True if a scalar header value holds a credential form (fail-closed for unsupported types)
    static bool headerScalarHoldsCredential(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return !SensitiveValueForms::chargeRedactionWork(\budget, \work, 1);
            case NT_STRING:
                return SensitiveValueForms::headerTextHoldsCredential(v, ctx, \budget, \work);
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_DATE:
                try {
                    return SensitiveValueForms::headerTextHoldsCredential(string(v), ctx, \budget, \work);
                } catch () {
                    # fail closed
                }
                return True;
        }
        return True;
    }

    #! Returns @ref True if a header value (scalar or list) holds a credential form
    static bool headerValueHoldsCredential(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (v.typeCode() != NT_LIST) {
            return SensitiveValueForms::headerScalarHoldsCredential(v, ctx, \budget, \work);
        }
        if (!SensitiveValueForms::chargeRedactionWork(\budget, \work, v.size() + 1)) {
            return True;
        }
        budget += v.size();
        work -= v.size();
        foreach auto elem in (v) {
            if (SensitiveValueForms::headerScalarHoldsCredential(elem, ctx, \budget, \work)) {
                return True;
            }
        }
        return False;
    }
}
}
