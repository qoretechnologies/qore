# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore CsvReadDataProvider class definition

/*  CsvReadDataProvider.qc Copyright 2012 - 2026 Qore Technologies, s.r.o.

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

#! The primary CsvUtil namespace; all classes used in the CsvUtil module should be inside this namespace
public namespace CsvUtil {
#! Provides a data provider for reading CSV files
/** Supports generic record search operators and options

    A provider made from a path (the \c "path" option or the constructor that takes a path) or from data (the
    \c "data" option) opens its input when it is created, to check that it can be read, and closes it again; then it
    opens its input again for each search and for each read of its record type, in the thread that does it, and keeps
    no input open in between.  So it can be searched any number of times and from any thread, and each search reads
    the input, and gives the record type of the input, as it is then: a search with conditions is checked against
    the fields of that input.  A search keeps its input open until it has read every record or is released.  The
    path is opened at a search with the access of the code that searches: a SandboxManager file-system policy that
    governs it applies, as for NdjsonReadDataProvider.  A provider made from a stream (the \c "stream" option or the
    constructor that takes a stream) reads the stream, which can be read only once, in its first search; a second
    search raises \c CSVREADDATAPROVIDER-ERROR.  The info of getAdditionalInfo() is that of the options, read when
    the provider is created (<a href="https://github.com/qoretechnologies/qore/issues/9422">issue 9422</a>).
*/
public class CsvReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "CsvReadDataProvider",
            "supports_read": True,
            "has_record": True,
            "supports_search_expressions": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions,
            "expressions": AbstractDataProvider::GenericExpressions,
        };

        #! Common character encodings of CSV input; any encoding supported by Qore can be used
        /** @since CsvUtil 1.12
        */
        const CsvEncodingValues = (
            <AllowedValueInfo>{
                "value": "UTF-8",
                "display_name": "UTF-8",
                "desc": "Unicode UTF-8; the default, and what most current systems export",
            },
            <AllowedValueInfo>{
                "value": "UTF-16",
                "display_name": "UTF-16",
                "desc": "Unicode UTF-16 with a byte order mark, as written by *Unicode Text* exports",
            },
            <AllowedValueInfo>{
                "value": "UTF-16LE",
                "display_name": "UTF-16 little endian",
                "desc": "Unicode UTF-16, little-endian, without a byte order mark",
            },
            <AllowedValueInfo>{
                "value": "UTF-16BE",
                "display_name": "UTF-16 big endian",
                "desc": "Unicode UTF-16, big-endian, without a byte order mark",
            },
            <AllowedValueInfo>{
                "value": "WINDOWS-1252",
                "display_name": "Windows Western European (1252)",
                "desc": "Windows code page 1252, as written by Excel *CSV* exports on Western European Windows "
                    "systems; has `€` and typographic quotes, unlike `ISO-8859-1`",
            },
            <AllowedValueInfo>{
                "value": "WINDOWS-1250",
                "display_name": "Windows Central European (1250)",
                "desc": "Windows code page 1250, for Czech, Polish, Slovak, Hungarian and other Central European "
                    "languages on Windows systems",
            },
            <AllowedValueInfo>{
                "value": "WINDOWS-1251",
                "display_name": "Windows Cyrillic (1251)",
                "desc": "Windows code page 1251, for Cyrillic languages on Windows systems",
            },
            <AllowedValueInfo>{
                "value": "ISO-8859-1",
                "display_name": "Latin-1 (ISO-8859-1)",
                "desc": "ISO Latin-1 for Western European languages; has no `€`",
            },
            <AllowedValueInfo>{
                "value": "ISO-8859-2",
                "display_name": "Latin-2 (ISO-8859-2)",
                "desc": "ISO Latin-2 for Central European languages",
            },
            <AllowedValueInfo>{
                "value": "ISO-8859-15",
                "display_name": "Latin-9 (ISO-8859-15)",
                "desc": "ISO Latin-9, Latin-1 with `€`",
            },
            <AllowedValueInfo>{
                "value": "US-ASCII",
                "display_name": "ASCII",
                "desc": "7-bit ASCII",
            },
        );

        #! Common CSV field separators; any string can be used
        /** @since CsvUtil 1.12
        */
        const CsvSeparatorValues = (
            <AllowedValueInfo>{
                "value": ",",
                "display_name": "Comma",
                "desc": "Comma (`,`); the default",
            },
            <AllowedValueInfo>{
                "value": ";",
                "display_name": "Semicolon",
                "desc": "Semicolon (`;`), as written by spreadsheet exports in locales that use a decimal comma",
            },
            <AllowedValueInfo>{
                "value": "\t",
                "display_name": "Tab",
                "desc": "Tab character, for tab-separated values (TSV)",
            },
            <AllowedValueInfo>{
                "value": "|",
                "display_name": "Pipe",
                "desc": "Vertical bar (`|`)",
            },
        );

        #! Common CSV quote characters; any character can be used
        /** @since CsvUtil 1.12
        */
        const CsvQuoteValues = (
            <AllowedValueInfo>{
                "value": "\"",
                "display_name": "Double quote",
                "desc": "Double quote (`\"`); the default",
            },
            <AllowedValueInfo>{
                "value": "'",
                "display_name": "Single quote",
                "desc": "Single quote / apostrophe (`'`)",
            },
        );

        #! Common CSV end-of-line sequences; the end of line is detected if none is given
        /** @since CsvUtil 1.12
        */
        const CsvEolValues = (
            <AllowedValueInfo>{
                "value": "\n",
                "display_name": "LF",
                "desc": "Line feed, as on Linux and macOS",
            },
            <AllowedValueInfo>{
                "value": "\r\n",
                "display_name": "CR LF",
                "desc": "Carriage return and line feed, as on Windows",
            },
            <AllowedValueInfo>{
                "value": "\r",
                "display_name": "CR",
                "desc": "Carriage return, as on classic Mac OS",
            },
        );

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "CSV input location",
                "short_desc": "The location of the input file",
                "type": AbstractDataProviderType::get(StringType, NOTHING, {
                    DTT_FromLocation: True,
                }),
                "desc": "The location of the CSV data; conflicts with `stream` and `data`; resolved with a call to "
                    "[FileLocationHandler::getBinaryStreamFromLocation()](https://qoretechnologies.com/manual/qorus/"
                    "current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html#a29c2338efc901a6b8f24542505e2a094); "
                    "for local `file://` locations, environment variables (`$VAR`, `${VAR}`, `$(VAR)`) are "
                    "substituted with `Util::substitute_env_vars()`, where an undefined variable becomes an empty "
                    "string and `$` has no escape syntax",
                "exclusive_with": ("stream", "data"),
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "Input data",
                "short_desc": "CSV data to process",
                "type": AbstractDataProviderTypeMap."data",
                "desc": "CSV data to process, as text or bytes; bytes are decoded with the `encoding` option; "
                    "conflicts with `stream` and `path`",
                "exclusive_with": ("path", "stream"),
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Input stream",
                "short_desc": "An input stream object for CSV data",
                "type": AbstractDataProviderType::get(new Type("InputStream")),
                "desc": "An input stream for CSV data; conflicts with `path` and `data`",
                "exclusive_with": ("path", "data"),
            },
            "date_format": <DataProviderOptionInfo>{
                "display_name": "Date format",
                "short_desc": "The default mask for date value input parsing",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The default date format for parsing `date` fields; see "
                    "[Date Mask Format](https://qoretechnologies.com/manual/qorus/current/qore/lang/html/"
                    "group__date__and__time__functions.html#date_mask) for more information on this option "
                    "(ex: `DD/MM/YYYY HH:mm:SS`)",
                "example_value": "DD/MM/YYYY HH:mm:SS",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Requires,
                        "option": "fields",
                        "desc": "applies only to fields that `fields` gives the `date` type; fields are strings by default",
                    },),
                },
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Input character encoding",
                "short_desc": "The Character encoding for the input file",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Character encoding of the input file, stream, or binary `data`; text `data` is read in "
                    "its own encoding, which is also the encoding of the output data.  Any character encoding "
                    "supported by Qore can be given; the allowed values list common ones",
                "default_value": "UTF-8",
                "allowed_values": CsvEncodingValues,
                "allowed_values_creatable": True,
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Ignored,
                        "option": "data",
                        "value_type": "string",
                        "desc": "text given in `data` is read in its own encoding; `encoding` applies only to a "
                            "file, a stream, or bytes in `data`",
                    },),
                },
            },
            "encoding_errors": EncodingErrorsOptionInfo,
            "eol": <DataProviderOptionInfo>{
                "display_name": "End of line chars",
                "short_desc": "The end of line / record character(s)",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The end of line character(s); if not specified, then the end-of-line characters will be "
                    "auto detected",
                "allowed_values": CsvEolValues,
                "allowed_values_creatable": True,
            },
            "fields": <DataProviderOptionInfo>{
                "display_name": "Field descriptions",
                "short_desc": "A hash describing the CSV fields on input",
                "type": AbstractDataProviderTypeMap."hash",
                "desc": "A hash describing the CSV fields on input. Keys are field names as given by the "
                    "`header_names` or `headers` options (if neither is used, field names are numbers starting "
                    "with `0`). Values are "
                    "[field types](https://qoretechnologies.com/manual/qorus/current/qore/modules/CsvUtil/html/"
                    "class_csv_util_1_1_abstract_csv_iterator.html#abstractcsviterator_option_field_types) "
                    "or a hash with the following keys:\n"
                    "- `type`: a [field type string](https://qoretechnologies.com/manual/qorus/current/qore/modules/"
                        "CsvUtil/html/class_csv_util_1_1_abstract_csv_iterator.html"
                        "#abstractcsviterator_option_field_types)\n"
                    "- `format`: for `date` types, a "
                        "[date format](https://qoretechnologies.com/manual/qorus/current/qore/lang/html/"
                        "group__date__and__time__functions.html#date_formatting); for `int`, `float`, or `number` "
                        "types, a number format string: "
                        "*<thousands_separator>*[*<decimal_separator>*[*<decimals>*]] "
                        "(e.g. `\".,3\"` = `.` thousands, `,` decimal, 3 decimal places)\n"
                    "- `mask`: for `date`, `int`, `float`, or `number` types, a mask that the value is read with, "
                        "such as `DD.MM.YYYY`, `hh:mm AM`, `#.##0,00` or `€#,##0.00`, so that a file written with a "
                        "mask is read with the same mask as the same values; a value that does not fit it is an "
                        "error; cannot be given with `format`; see "
                        "[ValueMask](https://qoretechnologies.com/manual/qorus/current/qore/modules/ValueMask/html/"
                        "index.html) for the masks\n"
                    "- `timezone`: for `date` types only; passed to "
                        "[TimeZone::constructor()](https://qoretechnologies.com/manual/qorus/current/qore/lang/html/"
                        "class_qore_1_1_time_zone.html#ab77972801cee2c9d116a9631dfd631d9) "
                        "to parse dates (overrides any default time zone; use when different columns have "
                        "different time zones)\n\n"
                    "**Note**: setting this value also sets `headers` if not set automatically with "
                    "`header_names`. If no field type is given, the default is `*string`. Invalid field names "
                    "in this option are ignored.",
            },
            "header_lines": <DataProviderOptionInfo>{
                "display_name": "Number of header lines",
                "short_desc": "The number of headers lines in the file",
                "type": AbstractDataProviderTypeMap."softint",
                "desc": "The number of header lines skipped at the start of the input; if `header_names` is `true` "
                    "and this option is not set, one header line is assumed",
                "default_value": 0,
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Default,
                        "option": "header_names",
                        "value": True,
                        "default_value": 1,
                        "desc": "when `header_names` is `true`, one header line is assumed",
                    },),
                },
            },
            "header_names": <DataProviderOptionInfo>{
                "display_name": "Automatically detect headers",
                "short_desc": "If true then headers will be automatically detected from the first header row",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "if `true` then the object will parse the header names from the first header row, in this "
                    "case if `header_lines` is not set explicitly, it will be assumed to be `1`",
                "default_value": False,
                "has_dependents": True,
            },
            "header_reorder": <DataProviderOptionInfo>{
                "display_name": "Enforce header order",
                "short_desc": "If true, then the input data will be reordered in the order of headers",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "If `true` (the default) then if `headers` are provided, then data fields are reordered to "
                    "follow headers",
                "default_value": True,
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Requires,
                        "option": "headers",
                        "desc": "fields are reordered only to follow header names, given in `headers` or read from "
                            "the input with `header_names`",
                    }, <DataProviderOptionInteraction>{
                        "kind": OI_Requires,
                        "option": "header_names",
                        "value": True,
                        "desc": "fields are reordered only to follow header names, given in `headers` or read from "
                            "the input with `header_names`",
                    }),
                },
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Header names",
                "short_desc": "List of header / column names for the data iterated",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "List of header / column names for the data iterated; if this is present, then "
                    "`header_names` must be `false`",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Conflicts,
                        "option": "header_names",
                        "value": True,
                        "desc": "`headers` cannot be given when `header_names` is `true`",
                    },),
                },
            },
            "ignore_empty": <DataProviderOptionInfo>{
                "display_name": "Ignore empty lines",
                "short_desc": "If true, empty lines will be ignored",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "If `true` (the default), empty lines are skipped; if `false`, an empty line is returned as a "
                    "record without values",
                "default_value": True,
            },
            "ignore_whitespace": <DataProviderOptionInfo>{
                "display_name": "Ignore leading and trailing whitespace",
                "short_desc": "If true, leading and trailing whitespace will be stripped from non-quoted fields",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "If `true` (the default), leading and trailing whitespace is stripped from non-quoted "
                    "fields; quoted fields are never changed",
                "default_value": True,
            },
            "number_format": <DataProviderOptionInfo>{
                "display_name": "Number format",
                "short_desc": "The default number format for parsing int, float, and number fields",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The default format for `int`, `float`, and `number` fields as a string giving the thousands "
                    "separator character followed by the decimal separator character (ex: `.,` for "
                    "continental-European-style numbers)",
                "example_value": ".,",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Requires,
                        "option": "fields",
                        "desc": "applies only to fields that `fields` gives the `int`, `float` or `number` type; fields are strings by default",
                    },),
                },
            },
            "quote": <DataProviderOptionInfo>{
                "display_name": "Quote char(s)",
                "short_desc": "The quote character(s)",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The field quote character (default: `\"`); a quote character in a quoted field is "
                    "escaped by doubling it",
                "default_value": "\"",
                "allowed_values": CsvQuoteValues,
                "allowed_values_creatable": True,
            },
            "quote_escape": <DataProviderOptionInfo>{
                "display_name": "Quote escape char(s)",
                "short_desc": "Characters before a quote that make it part of a field, for older files",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The escape character(s) before a `quote` character in a quoted field that make it part of "
                    "the field's text, in addition to doubling it.\n\n"
                    "By default, a quote in a quoted field is only escaped by doubling it, as in RFC 4180 CSV files "
                    "that spreadsheet programs and most applications write, and a backslash is an ordinary "
                    "character, so `\"C:\\data\\\"` is read as `C:\\data\\`.\n\n"
                    "Set to `\\` to read files that escape quotes with a backslash (`\\\"`), such as files "
                    "written by Qore's CSV writer before CsvUtil 1.12 with its default `quote_escape`.",
                "default_value": "",
                "example_value": "\\",
            },
            "separator": <DataProviderOptionInfo>{
                "display_name": "Field separator",
                "short_desc": "The field separator character(s)",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "the string separating the fields in the file (default: `,`)",
                "default_value": ",",
                "allowed_values": CsvSeparatorValues,
                "allowed_values_creatable": True,
            },
            "source_row": <DataProviderOptionInfo>{
                "display_name": "Include source row number",
                "short_desc": "Add a source_row int field with each record's 1-based physical starting line",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "If `true` (default `false`), adds an `int` field named `source_row` to every returned "
                    "record and to the provider's record type, holding the 1-based physical line number on which "
                    "the record starts in the input (counting title, header, blank, and any other physical lines).\n\n"
                    "Because a quoted field can contain newlines, a record may span multiple physical lines; "
                    "`source_row` always reports the first physical line on which the record starts, which differs "
                    "from the record's sequence number.\n\n"
                    "If the input already defines an output field named `source_row` when this option is enabled, "
                    "an `ABSTRACTCSVITERATOR-ERROR` exception is raised (the existing column is never overwritten "
                    "or silently renamed): at construction when `headers`, `fields`, or a multi-type spec come from "
                    "options, and at the first `getRecordType()` or `searchRecords()` call on the provider when "
                    "headers are read from the input via `header_names`. The collision check is case-sensitive on "
                    "output field names: `tolwr` lowercases headers from `headers` or `header_names` (so "
                    "`Source_Row` there collides when `tolwr` is `true`), whereas keys of the `fields` option are "
                    "not lowercased by `tolwr` (so `Source_Row` in `fields` is not a collision even with `tolwr`).",
                "default_value": False,
            },
            "timezone": <DataProviderOptionInfo>{
                "display_name": "Timezone region",
                "short_desc": "The timezone region to use when parsing dates",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The timezone region to use when parsing dates (ex: `Europe/Prague`); see "
                    "[TZ indentifier](https://en.wikipedia.org/wiki/List_of_tz_database_time_zones) for valid values",
                "example_value": "Europe/Prague",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Requires,
                        "option": "fields",
                        "desc": "applies only to fields that `fields` gives the `date` type; the default is the current time zone",
                    },),
                },
            },
            "tolwr": <DataProviderOptionInfo>{
                "display_name": "Convert headers to lower case",
                "short_desc": "Convert all header names to lower case",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "If `true` (default `false`), all header names will be converted to lower case letters",
                "default_value": False,
            },
            "verify_columns": <DataProviderOptionInfo>{
                "display_name": "Verify columns",
                "short_desc": "Verifies input data to ensure it has the expected structure",
                "type": AbstractDataProviderTypeMap."softbool",
                "desc": "if `true` (default `false`), if a line is parsed with a different column or field count "
                    "than other lines, an `ABSTRACTCSVITERATOR-ERROR` exception is raised; a header line that ends "
                    "with a separator has a last column without a name, which each line must have\n\n"
                    "Note that enabling this option will incur a performance penalty",
                "default_value": False,
            },
        };

        #! CSV iteration option list
        const list<string> CsvIterationOptionList = keys (ConstructorOptions - ("path", "data", "stream"));
    }

    private:internal {
        #! the permission to replace the references in the location, if there is one
        transient *EnvReferenceProof env_proof;

        #! the location that the permission is for
        transient *string env_location;

        #! makes a new iterator over the input of a provider made from a path or data; no value for a stream
        /** Not available to a derived class, as it is called with the location with the values of the variables
        */
        *code new_iterator;
    }

    private {
        #! the iterator of the only search of a provider made from a stream
        /** A provider made from a path or data has none: each of its searches makes an iterator of its own, which
            the search releases, and the iterator that the constructor makes over the input is released in the
            constructor, so that no input stays open (qoretechnologies/qore#9422)
        */
        *AbstractCsvIterator i;

        #! makes the iterator over the stream that the constructor opened on a path that can be read only once
        /** The iterator is made when the type or the records are read, as only the thread that makes an iterator can
            use it (qoretechnologies/qore#10454)
        */
        *code<AbstractCsvIterator()> stream_iterator;

        #! the iterator info (getAdditionalInfo()), read when the object is created
        hash<auto> iterator_info;

        #! stable object name for path-backed providers
        *string object_name;

        #! set when the stream of a provider made from a stream has been searched, or when reading its type has failed
        bool stream_searched = False;

        #! the error of the read of the record type that has used up the stream, if any
        *string stream_error;

        #! the record type last read
        /** A provider made from a stream reads it once, as its search releases the iterator when it has read every
            record; a provider made from a path or data reads the type of its input each time and keeps the type
            last read, which it gives again while the input has the same fields, so that the same type is returned
            for the same input (qoretechnologies/qore#9422)
        */
        *hash<string, AbstractDataField> record_type;

        #! the description of the fields of the record type last read, to tell whether a type read again is the same
        *hash<auto> record_type_desc;

        #! the names of the fields of the record type last read, in their order (a hash comparison ignores the order)
        *list<string> record_type_names;

        #! An empty input can have no fields; this is still a cached type
        bool record_type_read = False;
    }

    #! Creates the CsvReadDataProvider with the input data path and optionally an option hash
    /** @param path the input file to iterate
        @param opts a hash of optional options; see @ref abstractcsviterator_options for more information

        @throw ABSTRACTCSVITERATOR-ERROR invalid or unknown option; invalid data type for option; \c "header_names"
        is @ref True "True" and \c "headers" is also present; unknown field type

        @note The file is opened here, to check that it can be read, and closed again; each search and each read of
        the record type opens it again (qoretechnologies/qore#9422).  A path that is not a regular file, such as a named
        pipe, is opened once, and the provider can be searched once, in the thread that reads the record type if that
        is read before (qoretechnologies/qore#10454)
    */
    constructor(string path, *hash<auto> opts) {
        object_name = path;
        # the path is the creator's input (qore#7806)
        check_creator_file_access("the path of a CSV read data provider");
        Qore::InputStream is = new FileInputStream(path);
        code<AbstractCsvIterator()> make = AbstractCsvIterator sub () {
            # as CsvFileIterator reads the path
            return new CsvIterator(CsvByteOrderMark::getLineIterator(is, opts.encoding, opts.eol,
                opts.encoding_errors), opts);
        };
        setInputInfo(make());
        *string type = hstat(path).type;
        if (exists type && type != "REGULAR" && type != "DIRECTORY") {
            # opening a pipe again would wait for another writer and lose what was written to this stream
            stream_iterator = make;
            return;
        }
        # the path, checked above as the creator's input, is opened again for each search (qore#9422)
        new_iterator = AbstractCsvIterator sub () {
            return new CsvFileIterator(path, opts);
        };
    }

    #! Creates the CsvReadDataProvider with the input data stream and optionally an option hash
    /** @param stream the input stream to iterate
        @param opts a hash of optional options; see @ref abstractcsviterator_options for more information

        @throw ABSTRACTCSVITERATOR-ERROR invalid or unknown option; invalid data type for option; \c "header_names"
        is @ref True "True" and \c "headers" is also present; unknown field type

        @note A stream can be read only once: the provider can be searched once (qoretechnologies/qore#9422)
    */
    constructor(InputStream stream, *hash<auto> opts) {
        i = new CsvIterator(stream, opts.encoding, opts);
        iterator_info = i.getInfo();
    }

    #! Creates the object from constructor options
    /** @note With the \c "path" option, the location is opened here, to check that it can be read, and closed again;
        each search and each read of the record type opens it again, in the stricter of the
        @ref url_parse_modes "URL parse mode" of the code that creates the provider and the mode of the code that
        searches it.  With the \c "stream" option, the provider can be searched once (qoretechnologies/qore#9422).
        A location that can be read only once, such as a named pipe, is opened once, and the provider can be searched
        once, in the thread that reads the record type if that is read before (qoretechnologies/qore#10454)
    */
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("CONSTRUCTOR-ERROR", "cannot provide both \"stream\" and \"path\" options; use either one or "
                    "the other");
            }
            if (copts."data") {
                error("CONSTRUCTOR-ERROR", "cannot provide both \"path\" and \"data\" options; use either one or "
                    "the other");
            }
            object_name = copts.path;
            string location = copts.path;
            *string encoding = copts.encoding;
            hash<auto> iopts = copts{CsvIterationOptionList} - "encoding";
            # each search reads the location in the stricter of the creator's URL parse mode and that of the code that
            # searches
            UrlParseMode creator_url_mode = get_url_parse_mode();
            # the code that creates the object may hand on the permission to replace the references in the location
            env_proof = EnvReferenceProof::takeGranted(location);
            env_location = location;
            code<Qore::InputStream(*string)> open = Qore::InputStream sub (*string resolved) {
                return call_with_url_parse_mode_floor(creator_url_mode, Qore::InputStream sub () {
                    return FileLocationHandler::getBinaryStreamFromLocation(resolved ?? location);
                });
            };
            Qore::InputStream is = env_proof ? env_proof.readWith(location, open) : open();
            setInputInfo(new CsvIterator(is, encoding, iopts));
            code read_once = bool sub (string resolved) {
                return FileLocationHandler::isReadOnceLocation(resolved);
            };
            if (env_proof ? env_proof.readWith(location, read_once) : read_once(location)) {
                # opening a pipe again would wait for another writer and lose what was written to this stream
                stream_iterator = AbstractCsvIterator sub () {
                    return new CsvIterator(is, encoding, iopts);
                };
                return;
            }
            new_iterator = AbstractCsvIterator sub (*string resolved) {
                # the location is read again for each search (qore#9422)
                return new CsvIterator(open(resolved), encoding, iopts);
            };
            return;
        }
        if (copts."data") {
            if (copts.stream) {
                error("CONSTRUCTOR-ERROR", "cannot provide both \"stream\" and \"data\" options; use either one or "
                    "the other");
            }
            if (copts."data".typeCode() == NT_BINARY) {
                # bytes are decoded with the encoding option, as a file or stream is
                binary bin = copts."data";
                *string encoding = copts.encoding;
                hash<auto> iopts = copts{CsvIterationOptionList} - "encoding";
                new_iterator = AbstractCsvIterator sub () {
                    return new CsvIterator(new BinaryInputStream(bin), encoding, iopts);
                };
            } else {
                string str = copts."data";
                hash<auto> iopts = copts{CsvIterationOptionList};
                new_iterator = AbstractCsvIterator sub () {
                    return new CsvIterator(new StringInputStream(str), str.encoding(), iopts);
                };
            }
            setInputInfo(new_iterator());
            return;
        }
        if (copts.stream) {
            i = new CsvIterator(copts.stream, copts.encoding, copts{CsvIterationOptionList});
            iterator_info = i.getInfo();
            return;
        }
        # a provider with no input
        *string encoding = copts.encoding;
        hash<auto> iopts = copts{CsvIterationOptionList};
        new_iterator = AbstractCsvIterator sub () {
            return new CsvIterator(new StringInputStream(source: ""), encoding, iopts);
        };
        setInputInfo(new_iterator());
    }

    #! Returns the object name
    string getName() {
        # the location is given with any password masked (qore#9022)
        return object_name ? get_masked_url(object_name) : sprintf("stream %s", self.uniqueHash());
    }

    #! Returns additional data-provider-specific info
    /** The info is that of the iterator options, read when the object is created
    */
    *hash<auto> getAdditionalInfo() {
        return iterator_info;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @throw CSVREADDATAPROVIDER-ERROR the provider was made from a stream that a search has already read
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        return getSearchRecordIterator(where_cond, search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @throw CSVREADDATAPROVIDER-ERROR the provider was made from a stream that a search has already read
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        return getSearchRecordIterator(where_cond, search_options);
    }

    #! Keeps the info of the iterator that the constructor made over a repeatable input, which is then released
    /** The iterator has checked the options and opened the input, so that an input that cannot be read raises an
        error when the object is created; it is not kept, so that no input stays open (qoretechnologies/qore#9422)
    */
    private setInputInfo(AbstractCsvIterator ci) {
        iterator_info = ci.getInfo();
    }

    #! Returns a new iterator over a repeatable input
    private:internal AbstractCsvIterator makeIterator() {
        return env_proof ? env_proof.readWith(env_location, new_iterator) : new_iterator();
    }

    #! Returns the record iterator of a search
    /** A provider made from a path or data reads its input with an iterator of its own, made in the thread that
        searches, and gives the search the record type of the input that it reads; the stream of a provider made from
        a stream can be read only once (qoretechnologies/qore#9422)

        @throw CSVREADDATAPROVIDER-ERROR the provider was made from a stream that a search has already read
    */
    private DefaultRecordIterator<hash<auto>> getSearchRecordIterator(auto where_cond, *hash<auto> search_options) {
        if (new_iterator) {
            AbstractCsvIterator si = makeIterator();
            return new DefaultRecordIterator<hash<auto>>(si, where_cond, search_options,
                keepRecordType(readRecordType(si)));
        }
        # the type is read before the iterator is taken, as it cannot be read once the search has the stream
        *hash<string, AbstractDataField> rtype = getStreamRecordType();
        return new DefaultRecordIterator<hash<auto>>(takeStreamIterator(), where_cond, search_options, rtype);
    }

    #! Returns the iterator over the stream for the first search
    /** @throw CSVREADDATAPROVIDER-ERROR the stream has already been searched
    */
    private synchronized AbstractCsvIterator takeStreamIterator() {
        checkStreamUnused();
        stream_searched = True;
        AbstractCsvIterator rv = getStreamIterator();
        # the search's record iterator releases it when it has read every record
        remove i;
        return rv;
    }

    #! Raises an error if the stream has been searched or if reading its record type has failed
    private:internal checkStreamUnused() {
        if (stream_searched) {
            throw "CSVREADDATAPROVIDER-ERROR", sprintf("%s was made from a stream, which can be %s", getName(),
                stream_error
                    ? "read only once; the read of its record type has failed with " + stream_error
                    : "searched only once");
        }
    }

    #! Returns the iterator over the stream, which is made here for a path that can be read only once
    private synchronized AbstractCsvIterator getStreamIterator() {
        if (stream_iterator) {
            code<AbstractCsvIterator()> make = remove stream_iterator;
            i = make();
        }
        return i;
    }

    #! Returns the description of the record type, if any
    /** The type of a provider made from a path or data is that of its input as it is when it is read
        (qoretechnologies/qore#9422)
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        if (new_iterator) {
            # read with an iterator of its own, in this thread, which is released when this returns
            return keepRecordType(readRecordType(makeIterator()));
        }
        return getStreamRecordType();
    }

    #! Returns the record type of a provider made from a stream, read once
    /** The stream is peeked, so that its search still reads every record; the type is kept, as the search releases
        the iterator once it has read every record.  An error uses up the stream, as a part of it has been read: the
        stream is released, and a later read or search is refused

        @throw CSVREADDATAPROVIDER-ERROR the type could not be read before
    */
    private synchronized *hash<string, AbstractDataField> getStreamRecordType() {
        if (!record_type_read) {
            checkStreamUnused();
            try {
                # the type is always read before the stream is taken by a search (getSearchRecordIterator())
                record_type = readRecordType(getStreamIterator());
            } catch (hash<ExceptionInfo> ex) {
                # in another thread than that of the iterator nothing has been read
                if (ex.err != "ITERATOR-THREAD-ERROR") {
                    stream_searched = True;
                    stream_error = ex.err;
                    remove i;
                }
                rethrow;
            }
            record_type_read = True;
        }
        return record_type;
    }

    #! Returns the record type last read if the type given has the same fields in the same order, otherwise keeps and
    #! returns the type given
    private synchronized *hash<string, AbstractDataField> keepRecordType(*hash<string, AbstractDataField> rtype) {
        *hash<auto> desc = map {$1.key: CsvReadDataProvider::getFieldDesc($1.value.getInfo())}, rtype.pairIterator();
        *list<string> names = keys rtype;
        # the field order is the order of the columns of the input; it is compared on its own, as == on two hashes
        # ignores the order of their keys
        if (!record_type_read || names != record_type_names || desc != record_type_desc) {
            record_type = rtype;
            record_type_desc = desc;
            record_type_names = names;
            record_type_read = True;
        }
        return record_type;
    }

    #! Returns the field info given without the keys that identify each object (\c unique_key), at any depth
    private static auto getFieldDesc(auto info) {
        switch (info.typeCode()) {
            case NT_HASH:
                return map {$1.key: CsvReadDataProvider::getFieldDesc($1.value)}, info.pairIterator(),
                    $1.key != "unique_key";
            case NT_LIST:
                return map CsvReadDataProvider::getFieldDesc($1), info;
        }
        return info;
    }

    #! Returns the record type of an iterator, reading its first record if it has not read it yet
    private static *hash<string, AbstractDataField> readRecordType(AbstractCsvIterator ci) {
        if (!ci.valid()) {
            ci.peek();
        }
        return ci.getRecordType();
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! The conditions of searches are evaluated here, with the generic expressions
    private bool evaluatesSearchConditions() {
        return True;
    }
}
} # CsvUtil namespace
