# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Qore Programming Language
#
# Copyright 2003 - 2026 Qore Technologies, s.r.o.
#
# This library is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public
# License as published by the Free Software Foundation; either
# version 2.1 of the License, or (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with this library; if not, write to the Free Software
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA

#! Contains all public definitions in the YamlDocumentDataProvider module
public namespace YamlDocumentDataProvider {

#! Options for the YAML document data provider
public hashdecl YamlDocumentReadDataProviderOptions {
    #! Path to YAML file to read
    *string path;

    #! Input stream to read from
    *Qore::InputStream stream;

    #! YAML data as string
    *string data;

    #! Skip empty documents (default: True)
    bool skip_empty_documents = True;

    #! Maximum document count to read (0 = unlimited)
    int max_documents = 0;

    # Note: max_document_size option removed as it was not enforced by the underlying iterator

    #! Character encoding
    string encoding = DefaultEncoding;
}

#! YAML document stream read data provider
/** Provides DataProvider interface for reading YAML document streams.
    This enables integration with Qore's data provider framework for reading
    multi-document YAML files in a standardized way.

    @par Example: Using the data provider directly
    @code{.py}
YamlDocumentReadDataProvider provider({"path": "/path/to/docs.yaml"});
AbstractDataProviderRecordIterator iter = provider.searchRecords();
while (iter.next()) {
    hash<auto> record = iter.getValue();
    printf("Document: %y\n", record);
}
    @endcode

    @par Example: Using the factory
    @code{.py}
AbstractDataProvider provider = DataProvider::getFactoryObject("yamldoc", {"path": "/path/to/docs.yaml"});
    @endcode

    @par Example: Reading from string data
    @code{.py}
string yaml = "---\nname: Alice\n---\nname: Bob";
YamlDocumentReadDataProvider provider({"data": yaml});
    @endcode

    @see YamlDocumentDataProviderFactory for factory-based creation
    @see YamlDocumentIterator for lower-level iteration

    @since yaml 1.1
*/
public class YamlDocumentReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider information
        const ProviderInfo = <DataProviderInfo>{
            "name": "yamldoc",
            "desc": "YAML document stream data provider for reading multi-document YAML",
            "type": "YamlDocumentReadDataProvider",
            "supports_read": True,
            "supports_create": False,
            "supports_update": False,
            "supports_delete": False,
            "supports_request": False,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor option metadata with full documentation
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "File path",
                "short_desc": "Path to YAML file",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The filesystem path to the YAML file containing one or more documents. "
                        "Documents are separated by `---` markers.",
                "example_value": "/data/config.yaml",
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Input stream",
                "short_desc": "Input stream to read",
                "type": AbstractDataProviderTypeMap."any",
                "desc": "An `InputStream` object to read YAML documents from. Use this for "
                        "reading from network connections, compressed files, or other sources.",
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "YAML data",
                "short_desc": "YAML data as string",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "YAML data provided directly as a string, useful for embedded data "
                        "or testing scenarios.",
                "example_value": "---\nname: Alice\n---\nname: Bob",
            },
            "skip_empty_documents": <DataProviderOptionInfo>{
                "display_name": "Skip empty documents",
                "short_desc": "Skip empty documents",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "When `True` (default), documents that parse to `NOTHING` are skipped. "
                        "Set to `False` to include empty documents in iteration.",
                "default_value": True,
                "example_value": True,
            },
            "max_documents": <DataProviderOptionInfo>{
                "display_name": "Max documents",
                "short_desc": "Maximum documents to read",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum number of documents to read from the stream. Use `0` (default) "
                        "for unlimited. Useful for sampling or limiting memory usage.",
                "default_value": 0,
                "example_value": 100,
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Character encoding",
                "short_desc": "Input encoding",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Character encoding for reading the YAML data. Default: `UTF-8`.",
                "default_value": DefaultEncoding,
                "example_value": "UTF-8",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "UTF-8",
                        "display_name": "UTF-8",
                        "short_desc": "UTF-8 encoding (recommended)",
                        "desc": "UTF-8 encoding (recommended)",
                    },
                    <AllowedValueInfo>{
                        "value": "UTF-16",
                        "display_name": "UTF-16",
                        "short_desc": "UTF-16 encoding",
                        "desc": "UTF-16 encoding",
                    },
                    <AllowedValueInfo>{
                        "value": "ISO-8859-1",
                        "display_name": "ISO-8859-1",
                        "short_desc": "Latin-1 encoding",
                        "desc": "Latin-1 encoding",
                    },
                ),
            },
        };
    }

    private {
        #! Provider options
        hash<YamlDocumentReadDataProviderOptions> opts;
    }

    #! Creates the provider from typed options
    /** @param options provider options

        @throw YAML-PROVIDER-ERROR if no input source specified
    */
    constructor(hash<YamlDocumentReadDataProviderOptions> options) {
        if (!exists options.path && !exists options.stream && !exists options.data) {
            throw "YAML-PROVIDER-ERROR", "one of 'path', 'stream', or 'data' must be provided";
        }
        opts = options;
    }

    #! Creates the provider from untyped options
    constructor(*hash<auto> options) {
        if (!exists options.path && !exists options.stream && !exists options.data) {
            throw "YAML-PROVIDER-ERROR", "one of 'path', 'stream', or 'data' must be provided";
        }
        # Convert to typed options
        opts = cast<hash<YamlDocumentReadDataProviderOptions>>(options);
    }

    #! Returns the provider name
    string getName() {
        # the location is given with any password masked (qore#9022)
        return opts.path ? get_masked_url(opts.path) : "yamldoc";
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

    #! Returns provider description
    *string getDesc() {
        if (opts.path) {
            # the location is given with any password masked (qore#9022)
            return sprintf("YAML document provider for file: %s", get_masked_url(opts.path));
        } else if (opts.stream) {
            return "YAML document provider for input stream";
        }
        return "YAML document provider for inline data";
    }

    #! Returns the record iterator
    private AbstractDataProviderRecordIterator searchRecordsImpl(
            *hash<auto> where_cond, *hash<auto> search_options) {
        return new YamlDocumentRecordIterator(getDocumentIterator());
    }

    #! Returns provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Creates the underlying document iterator
    private YAML::YamlDocumentIterator getDocumentIterator() {
        hash<YAML::YamlDocumentIteratorOptions> iter_opts = <YAML::YamlDocumentIteratorOptions>{
            "skip_empty_documents": opts.skip_empty_documents,
            "max_documents": opts.max_documents,
            "encoding": opts.encoding,
        };

        if (exists opts.data) {
            return new YAML::YamlDocumentIterator(opts.data, iter_opts);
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
        return new YAML::YamlDocumentIterator(stream, iter_opts);
    }
}

#! Record iterator wrapper for YAML documents
class YamlDocumentRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator {
    private {
        YAML::YamlDocumentIterator iter;
    }

    constructor(YAML::YamlDocumentIterator iterator) {
        iter = iterator;
    }

    private bool nextImpl() {
        return iter.next();
    }

    hash<auto> getValue() {
        auto val = iter.getValue();
        # Wrap non-hash values in standard record format
        if (val.typeCode() != NT_HASH) {
            return {
                "document_number": iter.getDocumentNumber(),
                "value": val,
            };
        }
        return val;
    }

    bool valid() {
        return iter.valid();
    }
}

} # namespace YamlDocumentDataProvider
