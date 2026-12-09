# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore NdjsonReadDataProvider class definition

/*  Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the NdjsonDataProvider module
public namespace NdjsonDataProvider {
#! NDJSON read data provider constructor options
public hashdecl NdjsonReadDataProviderOptions {
    #! The path to the NDJSON file to read
    *string path;

    #! The input stream to read from
    *Qore::InputStream stream;

    #! The NDJSON data as a string
    *string data;

    #! Skip empty lines (default: True)
    bool skip_empty_lines = True;

    #! Skip invalid JSON lines instead of throwing an exception (default: False)
    /** A line read from a stream that is not valid in its encoding is skipped as well: with \c encoding_errors
        \c "raise", and with \c "keep" when the line cannot be processed
    */
    bool skip_invalid_json = False;

    #! Maximum line length in bytes (default: 10 MB)
    int max_line_length = DefaultMaxLineLength;

    #! Encoding for the input data (default: UTF-8)
    string encoding = DefaultEncoding;

    #! What a line read that is not valid in its encoding gives (default: \c "raise")
    /** One of the @ref encoding_errors_constants; see @ref ndjsondataprovider_encoding_errors
    */
    string encoding_errors = ENCODING_ERRORS_RAISE;
}

#! Data provider for reading NDJSON data
/** This data provider allows reading NDJSON data from files, streams, or strings
    using the DataProvider API.

    @par Example
    @code{.py}
    NdjsonReadDataProvider provider({"path": "data.ndjson"});
    AbstractDataProviderRecordIterator i = provider.searchRecords();
    map printf("Record: %y\n", $1), i;
    @endcode
*/
public class NdjsonReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "ndjson",
            "desc": "NDJSON data provider for reading Newline Delimited JSON data",
            "type": "NdjsonReadDataProvider",
            "supports_read": True,
            "supports_request": False,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "File path",
                "short_desc": "The path to the NDJSON file to read",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The filesystem path to the NDJSON file to read",
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Input stream",
                "short_desc": "The input stream to read from",
                "type": AbstractDataProviderTypeMap."any",
                "desc": "An input stream to read NDJSON data from",
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "Data",
                "short_desc": "NDJSON data as a string",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "NDJSON data provided directly as a string",
            },
            "skip_empty_lines": <DataProviderOptionInfo>{
                "display_name": "Skip empty lines",
                "short_desc": "Skip empty lines in the input",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True` (default), empty lines are skipped during iteration",
                "default_value": True,
            },
            "skip_invalid_json": <DataProviderOptionInfo>{
                "display_name": "Skip invalid JSON",
                "short_desc": "Skip invalid JSON lines instead of throwing",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True`, lines that fail to parse as JSON, and lines that are not valid in their "
                    "encoding (with `encoding_errors` = `raise`, or with `keep` when the line cannot be processed), "
                    "are skipped; if `False` (default), an exception is thrown",
                "default_value": False,
            },
            "max_line_length": <DataProviderOptionInfo>{
                "display_name": "Max line length",
                "short_desc": "Maximum line length in bytes",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum allowed length for a single line in bytes (default: 10 MB)",
                "default_value": DefaultMaxLineLength,
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Encoding",
                "short_desc": "Character encoding for the input",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The character encoding to use when reading the input (default: UTF-8)",
                "default_value": DefaultEncoding,
            },
            "encoding_errors": EncodingErrorsOptionInfo,
        };
    }

    private {
        #! Provider options
        hash<NdjsonReadDataProviderOptions> opts;
    }

    #! Creates the provider
    /** @param options provider options; one of path, stream, or data must be provided

        @throw NDJSON-ERROR if no input source is provided
    */
    constructor(hash<NdjsonReadDataProviderOptions> options) {
        if (!exists options.path && !exists options.stream && !exists options.data) {
            throw "NDJSON-ERROR", "one of 'path', 'stream', or 'data' must be provided";
        }
        opts = options;
        @debug {
            if (opts.path) {
                @debug("NdjsonReadDataProvider: reading from path %y", opts.path);
            } else if (opts.stream) {
                @debug("NdjsonReadDataProvider: reading from stream");
            } else {
                @debug("NdjsonReadDataProvider: reading from data string (%d bytes)", opts.data.size());
            }
        }
    }

    #! Creates the provider from a hash
    /** @param options provider options as a generic hash
    */
    constructor(*hash<auto> options) {
        hash<NdjsonReadDataProviderOptions> typed_opts();
        if (exists options.path) {
            typed_opts.path = options.path;
        }
        if (exists options.stream) {
            typed_opts.stream = options.stream;
        }
        if (exists options.data) {
            typed_opts.data = options.data;
        }
        if (exists options.skip_empty_lines) {
            typed_opts.skip_empty_lines = options.skip_empty_lines;
        }
        if (exists options.skip_invalid_json) {
            typed_opts.skip_invalid_json = options.skip_invalid_json;
        }
        if (exists options.max_line_length) {
            @assert(options.max_line_length > 0, "max_line_length must be positive");
            typed_opts.max_line_length = options.max_line_length;
        }
        if (exists options.encoding) {
            typed_opts.encoding = options.encoding;
        }
        if (exists options.encoding_errors) {
            typed_opts.encoding_errors = options.encoding_errors;
        }
        if (!exists typed_opts.path && !exists typed_opts.stream && !exists typed_opts.data) {
            throw "NDJSON-ERROR", "one of 'path', 'stream', or 'data' must be provided";
        }
        opts = typed_opts;
        @debug {
            if (opts.path) {
                @debug("NdjsonReadDataProvider: reading from path %y", opts.path);
            } else if (opts.stream) {
                @debug("NdjsonReadDataProvider: reading from stream");
            } else {
                @debug("NdjsonReadDataProvider: reading from data string (%d bytes)", opts.data.size());
            }
        }
    }

    #! Returns the data provider name
    string getName() {
        # the location is given with any password masked (qore#9022)
        return opts.path ? get_masked_url(opts.path) : "ndjson";
    }

    #! Returns the data provider description
    *string getDesc() {
        if (opts.path) {
            # the location is given with any password masked (qore#9022)
            return sprintf("NDJSON data provider for file: %s", get_masked_url(opts.path));
        }
        return "NDJSON data provider";
    }

    #! Returns an iterator for the records
    /** @param where_cond not used
        @param search_options not used

        @return an iterator for the NDJSON records
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return new NdjsonRecordIterator(getIterator());
    }

    #! Returns the iterator options
    private hash<NdjsonIteratorOptions> getIteratorOptions() {
        return <NdjsonIteratorOptions>{
            "skip_empty_lines": opts.skip_empty_lines,
            "skip_invalid_json": opts.skip_invalid_json,
            "max_line_length": opts.max_line_length,
            "encoding": opts.encoding,
            "encoding_errors": opts.encoding_errors,
        };
    }

    #! Creates and returns the appropriate iterator
    private AbstractIterator getIterator() {
        if (exists opts.data) {
            return new NdjsonIterator(opts.data, getIteratorOptions());
        }
        Qore::InputStream stream;
        if (exists opts.stream) {
            stream = opts.stream;
        } else {
            # the path is the creator's input (qore#7806)
            check_creator_file_access("the 'path' option");
            try {
                stream = new FileInputStream(opts.path);
            } catch (hash<ExceptionInfo> ex) {
                # the error gives the path with any password masked (qore#9022)
                rethrow ex.err, maskPathError(ex.desc, opts.path), ex.arg;
            }
        }
        return new InputStreamNdjsonIterator(stream, getIteratorOptions());
    }

    #! Returns the message of an error of the file with any password in its path masked (qore#9022)
    /** @param desc the message of the error
        @param path the path of the file

        @return the message as given if the path holds no password, the message with the path masked where it
        gives it as is, or \c "<masked>" if it gives the path in another form (for example with a NUL character
        escaped), as the password cannot be found in it then, if the path is masked whole (as get_masked_url() masks
        a path that the URL parser refuses), or if the rest of the message gives text that may be the password (see
        messageGivesSecret())
    */
    private static string maskPathError(string desc, string path) {
        string utf8;
        try {
            utf8 = convert_encoding(path, "UTF-8");
        } catch () {
            # a path that is not valid in its encoding cannot be checked
            return "<masked>";
        }
        string masked = get_masked_url(utf8);
        if (masked == utf8) {
            return desc;
        }
        string text;
        try {
            text = convert_encoding(desc, "UTF-8");
        } catch () {
            return "<masked>";
        }
        # the message must give the path as is, so that the password is found in it
        if (text.find(utf8) < 0) {
            return "<masked>";
        }
        # a path that is masked whole, as one that the URL parser refuses (ex: one with an ambiguous authority),
        # has no password that can be found in the rest of the message: the message is masked whole
        if (masked == "<masked>") {
            return "<masked>";
        }
        # ... and no other text that holds the password (a fail-safe): the text that the masking of the path hides,
        # between the parts that the path and the masked path have in common at their start and their end
        int len = min(utf8.length(), masked.length());
        int pre = 0;
        while (pre < len && utf8[pre] == masked[pre]) {
            ++pre;
        }
        int suf = 0;
        while (suf < (len - pre) && utf8[utf8.length() - suf - 1] == masked[masked.length() - suf - 1]) {
            ++suf;
        }
        string hidden = utf8.substr(pre, utf8.length() - pre - suf);
        # the message is not checked with get_masked_url(), as it is no URL: any text that the URL parser refuses,
        # such as a message with the path's '/' before its ':' and its '@' (an ambiguous authority) or with a ':'
        # that is not followed by a port, is "<masked>" for it (qore#8827)
        if (hidden.empty() || messageGivesSecret(text.split(utf8), hidden)) {
            return "<masked>";
        }
        return replace(text, utf8, masked);
    }

    #! Returns @ref True if a part of a message outside the path may give the password that the masking hid
    /** The candidates are the hidden text and each run of it between the delimiters \c ':', \c '@', \c '/',
        \c '?' and \c '#' (the parser can read a longer span than the password, such as up to a later \c '@'), as
        given and percent-decoded; a part gives a candidate if it has it as is or in another case, or if the part
        in its compared form has the candidate in its compared form: percent-decoded, without accents, in lower
        case and with only the ASCII letters and digits, so that an escaped, percent-encoded, case-changed or
        differently normalized form is found too.  A candidate without such letters or digits cannot be compared:
        the message is then taken to give it (correct over pretty)

        @param parts the parts of the message outside the occurrences of the path
        @param hidden the text that the masking of the path hid; not empty

        @return @ref True if a part may give the password or if it cannot be checked
    */
    private static bool messageGivesSecret(list<string> parts, string hidden) {
        try {
            list<string> cands = ();
            foreach string h in ((hidden, decode_url(hidden))) {
                cands += h;
                *list<*string> runs = (h =~ x/([^:@\/?#]+)/g);
                if (runs) {
                    cands += runs;
                }
            }
            list<hash<auto>> forms = map ("lwr": $1.lwr(), "cmp": getCompareForm($1)), parts;
            foreach string c in (cands) {
                if (c.empty()) {
                    continue;
                }
                string cmp = getCompareForm(c);
                if (cmp.empty()) {
                    return True;
                }
                string lwr = c.lwr();
                foreach hash<auto> f in (forms) {
                    if (f.lwr.find(lwr) >= 0 || f.cmp.find(cmp) >= 0) {
                        return True;
                    }
                }
            }
            return False;
        } catch () {
            # a text that cannot be decoded or compared is taken to give the password
            return True;
        }
    }

    #! Returns the form of a text in which messageGivesSecret() compares it: percent-decoded, without accents, in
    #! lower case and with only ASCII letters and digits
    private static string getCompareForm(string str) {
        string rv = decode_url(str).unaccent().lwr();
        rv =~ s/[^a-z0-9]//g;
        return rv;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

#! Record iterator wrapper for NDJSON data
public class NdjsonRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator {
    private {
        #! The underlying iterator
        AbstractIterator iter;

        #! Record type - auto type since records can be any JSON value
        AbstractDataProviderType record_type;
    }

    #! Creates the record iterator
    /** @param iterator the underlying NDJSON iterator
    */
    constructor(AbstractIterator iterator) {
        iter = iterator;
        record_type = AbstractDataProviderTypeMap."auto";
    }

    #! Advances to the next record
    private bool nextImpl() {
        return iter.next();
    }

    #! Returns the current record value
    hash<auto> getValue() {
        auto val = iter.getValue();
        # Wrap non-hash values in a hash with a "value" key
        if (val.typeCode() != NT_HASH) {
            return {"value": val};
        }
        return val;
    }

    #! Returns True if the iterator is valid
    bool valid() {
        return iter.valid();
    }

    #! Returns the record description, as AbstractDataProviderRecordIterator::getRecordType(), which this overrides
    /** @return the fields of the record type, if any (the generic \c auto type of NDJSON records has none)
    */
    *hash<string, AbstractDataField> getRecordType() {
        return record_type.getFields();
    }
}
}
