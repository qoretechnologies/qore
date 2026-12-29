# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SensitiveOptionEntries.qc finds the sensitive entries in the values of options

/*  SensitiveOptionEntries.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! What is sensitive in the value of an option
/** Either the whole value (@ref whole) or the entries named in @ref names; never holds a value

    @see @ref SensitiveOptionEntries::get()

    @since %DataProvider 3.67
*/
public hashdecl SensitiveValueInfo {
    #! @ref True if the whole value is sensitive
    bool whole = False;

    #! The names of the sensitive entries, spelled as in the value; set if @ref whole is @ref False
    *list<string> names;

    #! For names whose value is a hash that was judged itself: the names of its sensitive entries
    /** Every name here is also in @ref names, so a caller that does not look here takes the whole entry for sensitive
    */
    *hash<string, list<string>> nested;
}

#! Finds the sensitive options, and the sensitive entries of options, in option values
/** It needs only the declarations of the options and their values, and no object: it computes from its arguments,
    reads nothing else, and never returns a value or raises an exception with one.  A text value is parsed as a
    literal only: a file, a URL or an expression in it is not evaluated.

    Whatever it cannot judge is sensitive as a whole.

    @see
    - @ref dataprovider_sensitive_entries
    - @ref SensitiveOptionAudit finds options that should be declared and are not

    @since %DataProvider 3.67
*/
public class SensitiveOptionEntries {
    public {
        #! The rule for a hash of HTTP headers
        /** An entry is sensitive if
            @ref Qore::HTTPClient::isCredentialHeader() "HTTPClient::isCredentialHeader()" takes its name for that of
            a credential header
        */
        const string RuleHttpHeaders = "http-headers";

        #! The rule for a hash of the options of a client, such as \c restclient_options
        /** An entry is sensitive if @ref SensitiveOptionAudit::isCredentialName() takes its name for a credential;
            the entries \c headers and \c ping_headers are judged with the rule for HTTP headers, with the names listed
            in the entry \c sensitive_headers; any other hash, list or object is sensitive as a whole
        */
        const string RuleClientOptions = "client-options";

        #! The known rules
        const list<string> Rules = (RuleHttpHeaders, RuleClientOptions);

        #! The declaration of an option with a hash of HTTP headers
        const hash<SensitiveEntriesInfo> HttpHeaderEntries = <SensitiveEntriesInfo>{
            "rule": RuleHttpHeaders,
        };

        #! The declaration of an option with a hash of HTTP headers beside a \c sensitive_headers option
        const hash<SensitiveEntriesInfo> NamedHttpHeaderEntries = <SensitiveEntriesInfo>{
            "rule": RuleHttpHeaders,
            "names_option": "sensitive_headers",
        };

        #! The declaration of an option with a hash of the options of a client
        const hash<SensitiveEntriesInfo> ClientOptionEntries = <SensitiveEntriesInfo>{
            "rule": RuleClientOptions,
            # the text of the body can hold anything
            "names": ("ping_body",),
        };

        #! The names of the headers that are never sensitive by their name, in lower case
        const hash<string, bool> HarmlessHeaders = {
            "accept": True,
            "accept-encoding": True,
            "accept-language": True,
            "cache-control": True,
            "content-type": True,
            "user-agent": True,
        };
    }

    private:internal {
        #! The entries of the options of a client that hold HTTP headers
        const hash<string, bool> ClientHeaderOptions = {
            "headers": True,
            "ping_headers": True,
        };

        #! The value of an authorization header: a scheme and more text
        const LoginTextPattern = "^\\s*(?i:basic|bearer|digest|token)\\s+\\S";

        #! The value of an authorization header of a scheme that is less common: one word or a parameter after it
        const OtherLoginTextPattern = "^\\s*(?i:negotiate|ntlm|apikey|sharedkey|sharedkeylite|oauth|hawk|signature|"
            "sharedaccesssignature|aws4-[a-z0-9-]+)\\s+(\\S+\\s*$|[A-Za-z0-9_-]+\\s*=)";

        #! The most levels of lists and hashes in a value that are looked into; a deeper value is sensitive
        const int MaximumDepth = 16;

        #! The most different names of parameters in a URL that are looked at; a text with more is sensitive
        const int MaximumParameterNames = 1000;
    }

    #! Returns the sensitive options and the sensitive entries of options
    /** @param options the declarations of the options: name -> declaration (hashes derived from @ref BaseOptionInfo)
        @param values the values of the options
        @param for_display if @ref True, only the entries that the rules take for credentials are named, for a caller
        that shows the others; if not, every entry is named that is not known to be harmless, for a caller that
        stores or logs the values.  Every entry that is named for display is also named otherwise

        @param url the parsed URL of a connection with the options, if any (see @ref Qore::parse_url()): its user name
        and password are searched for in the entries like the values of the sensitive options
        @param other_values other hashes with values of the same options, if any, such as the ones that the options
        had before: those of the sensitive options are searched for in the entries too

        @return a hash with an entry for each option with a sensitive value, also for each option that is declared
        sensitive as a whole and has a value; @ref nothing if there are none

        @par Example:
        @code{.py}
*hash<string, hash<SensitiveValueInfo>> found = SensitiveOptionEntries::get(options, values, True);
map values{$1.key} = SensitiveOptionEntries::maskValue(values{$1.key}, $1.value), found.pairIterator();
        @endcode
    */
    static *hash<string, hash<SensitiveValueInfo>> get(*hash<auto> options, *hash<auto> values, *bool for_display,
            *hash<auto> url, *list<*hash<auto>> other_values) {
        hash<string, hash<SensitiveValueInfo>> rv = {};
        # the forms of the sensitive values, built when an entry has to be compared with them
        hash<auto> state = {
            "options": options,
            "values": values,
            "url": url,
            "other_values": other_values,
            "display": for_display ?? False,
            "budget": SensitiveValueForms::MaximumHeaderRedactionWork,
        };
        foreach hash<auto> i in (values.pairIterator()) {
            if (!exists i.value || i.value.typeCode() == NT_NULL) {
                continue;
            }
            *hash<SensitiveValueInfo> info;
            try {
                info = SensitiveOptionEntries::judgeOption(i.key, i.value, options{i.key}, \state);
            } catch () {
                # fail closed; the exception is not passed on, as it can hold a part of the value
                info = <SensitiveValueInfo>{"whole": True};
            }
            if (info) {
                rv{i.key} = info;
            }
        }
        return rv ?: NOTHING;
    }

    #! Returns the value of an option with its sensitive entries replaced
    /** @param value the value of the option
        @param info what is sensitive in it (see get())
        @param mask the text to give in the place of a sensitive value

        @return \a mask if the whole value is sensitive, otherwise the hash with the sensitive entries replaced; a text
        value is returned as the hash that it gives
    */
    static auto maskValue(auto value, hash<SensitiveValueInfo> info,
            string mask = SensitiveValueForms::RedactedValue) {
        if (info.whole) {
            return mask;
        }
        try {
            # hash<auto!>: the masks are strings, whatever the type of the values is
            hash<auto!> rv = value.typeCode() == NT_STRING ? parse_to_qore_literal_value(value) : value;
            foreach string name in (info.names) {
                if (*list<string> nested = info.nested{name}) {
                    hash<auto!> entries = rv{name};
                    map entries{$1} = mask, nested;
                    rv{name} = entries;
                } else {
                    rv{name} = mask;
                }
            }
            return rv;
        } catch () {
            # fail closed: this is not the value that was judged
        }
        return mask;
    }

    #! Returns the typed declaration of the sensitive entries of an option from a hash without a type
    /** For a declaration that was stored as data, or copied with functions that remove the types of hashes

        @param entries the declaration

        @return the declaration with its type; members that it does not have are ignored

        @throw RUNTIME-TYPE-ERROR a member has a value of a wrong type
    */
    static hash<SensitiveEntriesInfo> getDeclaration(hash<auto> entries) {
        hash<SensitiveEntriesInfo> rv = <SensitiveEntriesInfo>{"rule": entries.rule};
        if (entries.names) {
            rv.names = cast<list<string>>(entries.names);
        }
        if (entries.names_option) {
            rv.names_option = entries.names_option;
        }
        return rv;
    }

    #! Returns @ref True if a string, or a string in a list or hash, holds a credential by its text
    /** These are:
        - a URL with a password
        - a URL whose query or fragment has a parameter with a name that says that it holds a credential (see
          @ref SensitiveOptionAudit::isCredentialName() and @ref Qore::HTTPClient::isCredentialHeader())
        - a private key in PEM form
        - the value of an authorization header: \c Basic, \c Bearer, \c Digest or \c Token in any letter case, a space
          and more text, or the name of a less common scheme followed by one word or a parameter
        - any binary value
        - a list or hash with such a value, or with more than 16 levels
        - a text with parameters of more than 1000 different names, which are not all looked at
        - a string that cannot be searched, as it is not valid in its encoding

        A credential in the path of a URL, or one that is the user name of a URL without a password, cannot be
        recognized.  Objects and values of other types give @ref False.

        @param value the value to look at
        @param search_bytes if @ref True, the bytes of a binary value, and of a string that is not valid in its
        encoding, are searched as text, and only a value with a credential in it gives @ref True; for the information
        of an option that is declared without \c sensitive and \c sensitive_entries.  Only a credential in the form of
        text is found, and not a key in a binary form, for example
    */
    static bool holdsCredential(auto value, bool search_bytes = False) {
        return SensitiveOptionEntries::valueHoldsCredential(value, 0, search_bytes);
    }

    #! Returns @ref True if a value at a level of lists and hashes holds a credential; see holdsCredential()
    private:internal static bool valueHoldsCredential(auto value, int depth, bool search_bytes) {
        switch (value.typeCode()) {
            case NT_STRING:
                try {
                    return search_bytes && !value.isEncodingValid()
                        ? SensitiveOptionEntries::bytesHoldCredential(binary(value))
                        : SensitiveOptionEntries::textHoldsCredential(value);
                } catch () {
                    # fail closed
                }
                return True;
            case NT_BINARY:
                if (search_bytes) {
                    try {
                        return SensitiveOptionEntries::bytesHoldCredential(value);
                    } catch () {
                        # fail closed
                    }
                }
                return True;
            case NT_LIST:
                if (depth >= MaximumDepth) {
                    return True;
                }
                foreach auto elem in (value) {
                    if (SensitiveOptionEntries::valueHoldsCredential(elem, depth + 1, search_bytes)) {
                        return True;
                    }
                }
                return False;
            case NT_HASH:
                if (depth >= MaximumDepth) {
                    return True;
                }
                foreach hash<auto> i in (value.pairIterator()) {
                    if (SensitiveOptionEntries::valueHoldsCredential(i.key, depth + 1, search_bytes)
                            || SensitiveOptionEntries::valueHoldsCredential(i.value, depth + 1, search_bytes)) {
                        return True;
                    }
                }
                return False;
        }
        return False;
    }

    #! Returns @ref True if bytes hold a credential when they are read as text with one character for each byte
    /** They are read a second time without NUL bytes and without other bytes that are not printable ASCII at the start,
        as text in UTF-16 or after a byte order mark has them
    */
    private:internal static bool bytesHoldCredential(binary bytes) {
        string text = convert_encoding(binary_to_string(bytes, "ISO-8859-1"), "UTF-8");
        if (SensitiveOptionEntries::textHoldsCredential(text)) {
            return True;
        }
        text =~ s/\x00//g;
        text =~ s/^[^\x21-\x7e]+//;
        return SensitiveOptionEntries::textHoldsCredential(text);
    }

    #! Returns @ref True if a text holds a credential; see holdsCredential()
    private:internal static bool textHoldsCredential(string text) {
        string s = text.encoding() == "UTF-8" ? text : convert_encoding(text, "UTF-8");
        if (!s.isEncodingValid()) {
            return True;
        }
        int colon = s.find(":");
        if (colon >= 0 && s.find("@", colon + 1) > colon && get_masked_url(s) != s) {
            return True;
        }
        if (sensitive_text_has_private_key(s) || regex(s, LoginTextPattern) || regex(s, OtherLoginTextPattern)) {
            return True;
        }
        int start = s.find("?");
        int fragment = s.find("#");
        if (fragment >= 0 && (start < 0 || fragment < start)) {
            start = fragment;
        }
        if (start < 0) {
            return False;
        }
        hash<string, bool> seen = {};
        foreach string param in ((s.substr(start + 1) =~ x/([^&;?#]+)/g) ?? ()) {
            int eq = param.find("=");
            # a parameter without a value holds nothing
            if (eq <= 0 || eq == param.length() - 1) {
                continue;
            }
            string name = param.substr(0, eq);
            if (seen{name}) {
                continue;
            }
            if (seen.size() == MaximumParameterNames) {
                return True;
            }
            seen{name} = True;
            name = decode_url(name);
            if (SensitiveOptionAudit::isCredentialName(name) || SensitiveValueForms::isSensitiveHeader(name)) {
                return True;
            }
        }
        return False;
    }

    #! Judges the value of an option; returns @ref nothing if nothing in it is sensitive
    private:internal static *hash<SensitiveValueInfo> judgeOption(string name, auto value, *hash<auto> info,
            reference<hash<auto>> state) {
        if (!info) {
            # an option that the declarations do not have
            return (value.typeCode() == NT_HASH || value.typeCode() == NT_LIST || value.typeCode() == NT_OBJECT
                    # nobody knows what a text is, so only a caller that shows the values gets it
                    || (!state.display && value.typeCode() == NT_STRING && value.val())
                    || SensitiveOptionAudit::isCredentialName(name) || SensitiveOptionEntries::holdsCredential(value))
                ? <SensitiveValueInfo>{"whole": True}
                : NOTHING;
        }
        if (info.sensitive) {
            return <SensitiveValueInfo>{"whole": True};
        }
        *hash<auto> entries = info.sensitive_entries;
        if (!entries) {
            return SensitiveOptionEntries::holdsCredential(value) ? <SensitiveValueInfo>{"whole": True} : NOTHING;
        }
        if (entries.rule != RuleHttpHeaders && entries.rule != RuleClientOptions) {
            return <SensitiveValueInfo>{"whole": True};
        }
        # each check is made in both forms, and the strict form only adds to what it finds: the checks share a budget
        # of work, so a check left out in one form would change what the next ones find
        bool strict_whole;
        if (value.typeCode() == NT_STRING) {
            if (!value.val()) {
                # an empty text has no entries
                return;
            }
            # a caller that stores the value has a text, and no entries that it could treat apart
            strict_whole = True;
            value = parse_to_qore_literal_value(value);
        }
        if (value.typeCode() != NT_HASH) {
            return <SensitiveValueInfo>{"whole": True};
        }
        hash<string, bool> names = (map {$1.lwr(): True}, entries.names) ?? {};
        if (entries.names_option) {
            auto more = state.values{entries.names_option};
            bool ok = SensitiveOptionEntries::addNames(\names, more);
            if (!ok || !(state.options.hasKey(entries.names_option) || exists more)) {
                strict_whole = True;
            }
        }
        *hash<auto> ctx = SensitiveOptionEntries::getForms(\state);
        *hash<SensitiveValueInfo> rv = entries.rule == RuleHttpHeaders
            ? SensitiveOptionEntries::judgeHeaders(value, names, ctx, \state)
            : SensitiveOptionEntries::judgeClientOptions(value, names, ctx, \state);
        return (strict_whole && !state.display) ? <SensitiveValueInfo>{"whole": True} : rv;
    }

    #! Adds the names in the value of an option to a set of names; returns @ref False if it is not a list
    /** @throw SENSITIVE-ENTRIES-ERROR the value has names that cannot be read
    */
    private:internal static bool addNames(reference<hash<string, bool>> names, auto value) {
        if (!exists value || value.typeCode() == NT_NULL) {
            return True;
        }
        map names{$1} = True, SensitiveValueForms::getHeaderNames(value);
        return value.typeCode() == NT_LIST;
    }

    #! Returns the forms of the sensitive values of the options, or raises an exception if they cannot be built
    private:internal static hash<auto> getForms(reference<hash<auto>> state) {
        if (state.forms_failed) {
            # not built again for each option: the limit of the forms is high
            throw "SENSITIVE-ENTRIES-ERROR", "the forms of the sensitive values could not be built";
        }
        if (!state.forms) {
            on_error state.forms_failed = True;
            # with the options that the declarations do not have and whose names say that they hold a credential
            state.sources = SensitiveOptionEntries::getSources(((select keys state.options,
                state.options{$1}.sensitive) ?? ()) + ((select keys state.values, !state.options{$1}
                && SensitiveOptionAudit::isCredentialName($1)) ?? ()), state.values, state.url,
                state.other_values);
            state.sources = SensitiveOptionEntries::addEntrySources(state.sources, state.options,
                (state.values,) + (state.other_values ?? ()));
            state.forms = SensitiveValueForms::collectHeaderRedactionContext(state.sources);
        }
        return state.forms;
    }

    #! Adds the credentials in the options that are declared with the rule for the options of a client
    /** So that they are found in the other options too.  Only the entries whose names say that they hold a credential,
        and those that the declaration names, are added; a credential in the headers of the options of a client is not

        @param sources the sensitive values (see SensitiveValueForms::collectHeaderRedactionSources())
        @param options the declarations of the options
        @param values hashes with values of the options

        @return the values with the ones found

        @throw SENSITIVE-ENTRIES-ERROR a credential has too many levels, or names of entries cannot be read
    */
    static hash<auto> addEntrySources(hash<auto> sources, *hash<auto> options, *list<auto> values) {
        foreach string option in (keys options) {
            *hash<auto> entries = options{option}.sensitive_entries;
            if (entries.rule != RuleClientOptions || options{option}.sensitive) {
                continue;
            }
            hash<string, bool> names = (map {$1.lwr(): True}, entries.names) ?? {};
            foreach *hash<auto> src in (values) {
                auto value = src{option};
                hash<string, bool> all_names = names;
                if (entries.names_option) {
                    SensitiveOptionEntries::addNames(\all_names, src{entries.names_option});
                }
                if (value.typeCode() == NT_STRING) {
                    try {
                        value = parse_to_qore_literal_value(value);
                    } catch () {
                        # the option is sensitive as a whole, and has no entries
                        continue;
                    }
                }
                if (value.typeCode() != NT_HASH) {
                    continue;
                }
                list<string> own = (select keys value, all_names{$1.lwr()}
                    || SensitiveOptionAudit::isCredentialName($1)) ?? ();
                if (!own) {
                    continue;
                }
                # the names of the headers in it count for its own headers only
                hash<auto> more = SensitiveOptionEntries::getSources(own, value - "sensitive_headers");
                foreach string key in (("secrets", "passwords", "usernames", "client_ids", "client_secrets")) {
                    sources{key} += more{key};
                }
            }
        }
        return sources;
    }

    #! Returns the sensitive values to build forms from, with those inside of lists and hashes
    /** @param sensitive the names of the sensitive options
        @param values the values of the options
        @param url the parsed URL, if any
        @param other_values other hashes with values of the same options

        @return the values (see SensitiveValueForms::collectHeaderRedactionSources())

        @throw SENSITIVE-ENTRIES-ERROR a sensitive value has too many levels
    */
    static hash<auto> getSources(list<string> sensitive, *hash<auto> values,
            *hash<auto> url, *list<*hash<auto>> other_values) {
        hash<auto> rv = SensitiveValueForms::collectHeaderRedactionSources(sensitive, values, NOTHING, NOTHING, url);
        foreach *hash<auto> other in (other_values) {
            hash<auto> more = SensitiveValueForms::collectHeaderRedactionSources(sensitive, other);
            foreach string key in (keys more) {
                if (more{key}.typeCode() == NT_LIST) {
                    rv{key} += more{key};
                }
            }
        }
        foreach string key in (("secrets", "passwords")) {
            list<auto> flat = ();
            foreach auto v in (rv{key}) {
                SensitiveOptionEntries::addValues(\flat, v, 0);
            }
            rv{key} = flat;
        }
        return rv;
    }

    #! Adds a value, or the values in a list or hash, to a list; yes/no values in them are left out
    /** A key of a hash is added too, unless it can be the name of the value: only ASCII letters, \c "_", \c "-" and
        \c "."
    */
    private:internal static addValues(reference<list<auto>> values, auto value, int depth) {
        if (value.typeCode() != NT_LIST && value.typeCode() != NT_HASH) {
            if (!depth || value.typeCode() != NT_BOOLEAN) {
                push values, value;
            }
            return;
        }
        if (depth >= MaximumDepth) {
            throw "SENSITIVE-ENTRIES-ERROR", "a sensitive value has too many levels";
        }
        if (value.typeCode() == NT_HASH) {
            foreach string key in (keys value) {
                if (key !~ /^[A-Za-z_.-]*$/) {
                    push values, key;
                }
            }
        }
        foreach auto v in (value.typeCode() == NT_HASH ? value.values() : value) {
            SensitiveOptionEntries::addValues(\values, v, depth + 1);
        }
    }

    #! Judges a hash of HTTP headers
    private:internal static *hash<SensitiveValueInfo> judgeHeaders(hash<auto> headers, hash<string, bool> names,
            hash<auto> forms, reference<hash<auto>> state) {
        list<string> rv = ();
        int budget = state.budget;
        int work = 0;
        on_exit {
            state.budget = budget;
        }
        foreach hash<auto> i in (headers.pairIterator()) {
            # the result has the name, which must not hold a sensitive value itself
            if (!SensitiveValueForms::headerTextShown(i.key, forms, \budget, \work)
                    || SensitiveOptionEntries::holdsCredential(i.key)) {
                return <SensitiveValueInfo>{"whole": True};
            }
            # the check with a budget comes before the one of the text, which then has only as much to do as was paid
            # for, and before the one of the strict form, so that both forms use the same budget
            if (SensitiveValueForms::isSensitiveHeader(i.key, names)
                    # such as the one that an option of the connection names for its token
                    || (forms.extra_headers && forms.extra_headers{i.key.lwr()})
                    || !SensitiveValueForms::headerValueShown(i.value, forms, \budget, \work)
                    || SensitiveOptionEntries::holdsCredential(i.value)
                    || (!state.display && !SensitiveOptionEntries::isHarmlessHeader(i.key, i.value))) {
                push rv, i.key;
            }
        }
        return rv ? <SensitiveValueInfo>{"names": rv} : NOTHING;
    }

    #! Returns @ref True if a header is known to be harmless by its name, and has a plain value
    /** The name is compared as it is, so one with a space or a control character is not harmless
    */
    private:internal static bool isHarmlessHeader(string name, auto value) {
        if (!HarmlessHeaders{name.lwr()}) {
            return False;
        }
        if (value.typeCode() != NT_LIST) {
            return SensitiveOptionEntries::isPlainHeaderValue(value);
        }
        foreach auto elem in (value) {
            if (!SensitiveOptionEntries::isPlainHeaderValue(elem)) {
                return False;
            }
        }
        return True;
    }

    #! Returns @ref True for a string in one line and a number
    private:internal static bool isPlainHeaderValue(auto value) {
        switch (value.typeCode()) {
            case NT_STRING:
                return value !~ /[\r\n]/;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return True;
        }
        return False;
    }

    #! Judges a hash of the options of a client
    private:internal static *hash<SensitiveValueInfo> judgeClientOptions(hash<auto> opts, hash<string, bool> names,
            hash<auto> forms, reference<hash<auto>> state) {
        hash<string, bool> header_names = {};
        bool header_names_ok;
        # if the names cannot be read, nobody knows which headers they are: no header is shown
        bool header_names_lost;
        try {
            header_names_ok = SensitiveOptionEntries::addNames(\header_names, opts.sensitive_headers);
        } catch () {
            header_names_lost = True;
        }

        list<string> rv = ();
        hash<string, list<string>> nested = {};
        foreach hash<auto> i in (opts.pairIterator()) {
            int budget = state.budget;
            int work = 0;
            bool shown = SensitiveValueForms::headerTextShown(i.key, forms, \budget, \work)
                && !SensitiveOptionEntries::holdsCredential(i.key);
            state.budget = budget;
            if (!shown) {
                return <SensitiveValueInfo>{"whole": True};
            }
            if (names{i.key.lwr()} || SensitiveOptionAudit::isCredentialName(i.key)) {
                push rv, i.key;
                continue;
            }
            if (ClientHeaderOptions{i.key} && i.value.val() && i.value.typeCode() != NT_HASH) {
                # a text or list has no entries that could be named
                push rv, i.key;
                continue;
            }
            if (ClientHeaderOptions{i.key} && i.value.typeCode() == NT_HASH) {
                *hash<SensitiveValueInfo> info = SensitiveOptionEntries::judgeHeaders(i.value, header_names, forms,
                    \state);
                if (header_names_lost || (!state.display && !header_names_ok)) {
                    info = <SensitiveValueInfo>{"whole": True};
                }
                if (info) {
                    push rv, i.key;
                    if (!info.whole) {
                        nested{i.key} = info.names;
                    }
                }
                continue;
            }
            if (SensitiveOptionEntries::isSensitiveClientValue(i.value, forms, \state)) {
                push rv, i.key;
            }
        }
        if (!rv) {
            return;
        }
        hash<SensitiveValueInfo> info = <SensitiveValueInfo>{"names": rv};
        if (nested) {
            info.nested = nested;
        }
        return info;
    }

    #! Returns @ref True if the value of a client's option is sensitive, whatever its name is
    private:internal static bool isSensitiveClientValue(auto value, hash<auto> forms, reference<hash<auto>> state) {
        switch (value.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_BOOLEAN:
                return False;
            case NT_STRING:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_DATE:
                break;
            default:
                # a hash, a list, an object, binary data
                return True;
        }
        int budget = state.budget;
        int work = 0;
        on_exit {
            state.budget = budget;
        }
        # the check with a budget comes first, as for a header
        return !SensitiveValueForms::headerValueShown(value.typeCode() == NT_NUMBER ? string(value) : value, forms,
            \budget, \work)
            || (value.typeCode() == NT_STRING
                && (!state.display || SensitiveOptionEntries::holdsCredential(value)));
    }
}

#! Returns @ref True if a text has the first line of a PEM private key block
/** Decides only if a text is shown, so a block that is cut off or not valid counts as well, which
    @ref Qore::SSLPrivateKey::hasPemPrivateKey() "SSLPrivateKey::hasPemPrivateKey()" does not report.
*/
bool sub sensitive_text_has_private_key(string text) {
    return text =~ /-----BEGIN [A-Z0-9 ]*PRIVATE KEY/;
}
}
