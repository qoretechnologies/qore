# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore AbstractCsvIterator class definition

/*  AbstractCsvIterator.qc Copyright 2012 - 2026 Qore Technologies, s.r.o.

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

#! the CsvUtil namespace. All classes used in the CsvUtil module should be inside this namespace
public namespace CsvUtil {
    #! the AbstractCsvIterator class is an abstract base class that allows abstract CSV data to be iterated
    /**
        @section abstractcsviterator_options AbstractCsvIterator Constructor Option Hash Overview
        The AbstractCsvIterator class constructor takes an optional hash with possible keys given in the following table.  Note that
        key names are case-sensitive, and data types are soft (conversions are made when possible).

        <b>AbstractCsvIterator Options</b>
        |!Option|!Data Type|!Description
        |\c "date_format"|@ref string_type "string"|the default date format for \c "date" fields (see @ref date_formatting "date formatting" for the value in this case)
        |\c "encoding"|@ref string_type "string"|the @ref character_encoding "character encoding" for the file (and for tagging string data read); if the value of this key is not a string then it will be ignored; a byte order mark at the start of UTF-8 or UTF-16 data is skipped (see @ref csvutil_bom)
        |\c "encoding_errors"|@ref string_type "string"|what text read that is not valid in the \c "encoding" gives, one of the @ref encoding_errors_constants: \c "raise" (the default) raises \c INVALID-ENCODING, \c "latin1" reads the invalid line as \c ISO-8859-1 with its bytes, \c "keep" keeps it in the encoding without a check (a line that is not valid then raises \c INVALID-ENCODING when it is split into fields); applies to the data read from a file or a stream; the lines of a string (@ref CsvUtil::CsvDataIterator "CsvDataIterator") or of a line iterator given to @ref CsvUtil::CsvIterator "CsvIterator" are not checked by the iterator; see @ref encoding_errors (@since %CsvUtil 1.12)
        |\c "eol"|@ref string_type "string"|the end of line character(s) (default: auto-detect); if the value of this key is not a string then it will be ignored
        |\c "header_lines"|@ref int_type "int"|the number of headers lines in the file (if not present and \c "header_names" is @ref True "True", assumed to be \c 1)
        |\c "header_names"|\c bool|if @ref True "True" then the object will parse the header names from \
            the first header row, in this case if \c "header_lines" is not set explicitly, it will be assumed to be \
            \c 1. In case of multi-type lines \c "header_names" must be @ref False "False".
        |\c "header_reorder"|\c bool|if @ref True "True" (default value) then if \"headers\" are provided by options or read from file then data fields are reordered to follow headers. It has a major effect on the return value of @ref AbstractCsvIterator::getRecordList() and also a minor effect on the hash result of AbstractCsvIterator::getRecord() when a program  depends on the order of keys. If this value is @ref False "False" then fields not yet specified are pushed at the end of the field definition.
        |\c "ignore_empty"|\c bool|if @ref True "True" (the default) then empty lines will be ignored; this option is processed with @ref Qore::parse_boolean() "parse_boolean()"
        |\c "ignore_whitespace"|\c bool|if @ref True "True" (the default) then leading and trailing whitespace will be stripped from non-quoted fields; this option is processed with @ref Qore::parse_boolean() "parse_boolean()"
        |\c "number_format"|@ref string_type "string"|the default format for \c "int", \c "float", and \c "number" fields as a string giving the thousands separator character (\c "?" for none) optionally followed by a different decimal separator character and, for output, the number of decimals (ex: \c ".," for continental-European-style numbers); an \c "int" value with the decimal separator is invalid, and so is a value whose thousands separators do not separate groups of three digits (\c "1.5" with \c ".,"; the groups before the last one can have one to three digits)
        |\c "quote"|@ref string_type "string"|the field quote character (default: \c '\"'); a quote character in a quoted field is escaped by doubling it, as in RFC 4180 CSV data
        |\c "quote_escape"|@ref string_type "string"|the escape character(s) before a \c "quote" character in a quoted field that make it part of the field's text, in addition to doubling it; if not given or an empty string (the default), or if it is the quote character itself, a quote character in a quoted field is only escaped by doubling it and a backslash is an ordinary character, as in RFC 4180 CSV data; set to \c '\\' for data written by %CsvUtil before 1.12 with its default \c "quote_escape" (@since %CsvUtil 1.12)
        |\c "separator"|@ref string_type "string"|the string separating the fields in the file (default: \c ",")
        |\c "source_row"|\c bool|if @ref True "True" (default @ref False "False"), adds an \c int field named \
            \c "source_row" to each returned record hash (not to @ref AbstractCsvIterator::getRecordList() \
            "getRecordList()", which returns only CSV column values) holding the 1-based physical line number on \
            which the record starts in the input, counting title, header, blank, and any other physical lines; for \
            a quoted multi-line record this is its first physical line (which differs from the record sequence \
            number returned by @ref AbstractCsvIterator::index() "index()"); raises \c ABSTRACTCSVITERATOR-ERROR \
            if the input already defines an output field named \c "source_row": checked at construction when \
            \c "headers", \c "fields", or a multi-type spec come from options, and when headers are read from the \
            input via \c "header_names", at the first @ref AbstractCsvIterator::next() "next()" or \
            @ref AbstractCsvIterator::peek() "peek()" on the iterator (calling \
            @ref AbstractCsvIterator::getRecordType() "getRecordType()" on the iterator before the first read does \
            not read headers or raise; on @ref CsvUtil::CsvReadDataProvider "CsvReadDataProvider", \
            \c getRecordType() and \c searchRecords() read the first record and raise). The collision check is \
            case-sensitive on output field names: \c "tolwr" lowercases headers from \c "headers" or \
            \c "header_names" (so \c "Source_Row" there collides when \c "tolwr" is @ref True "True"), whereas \
            keys of the \c "fields" option are not lowercased by \c "tolwr" (so \c "Source_Row" in \c "fields" is \
            not a collision even with \c "tolwr") (@since %CsvUtil 1.14)
        |\c "timezone"|@ref string_type "string"|the timezone to use when parsing dates (will be passed to @ref Qore::TimeZone::constructor())
        |\c "tolwr"|\c bool|if @ref True "True" then all header names will be converted to lower case letters
        |\c "verify_columns"|\c bool|if @ref True "True" (the default is @ref False "False") then a line that does not have the number of columns of the header or of a record type raises \c ABSTRACTCSVITERATOR-ERROR; an empty field after a separator at the end of a line counts as a column, with or without quotes, so that a header line that ends with a separator has a last column without a name, which each line must have

        <b>AbstractCsvIterator Single-type-only Options </b>
        |!Option|!Data Type|!Description
        |\c "headers"|@ref list_type "list" of @ref string_type "strings"|list of header / column names for the data iterated; if this is present, then \c "header_names" must be @ref False "False".
        |\c "fields"|@ref hash|the keys are field names as given by the \a header_names or \a headers option (in case neither of these options are used, then field names are numbers starting with \c "0") and the values are either strings (one of @ref abstractcsviterator_option_field_types giving the data type for the field) or a @ref abstractcsviterator_option_field_hash describing the field; also sets \a headers if not set automatically with \c "header_names"; if no field type is given, the default is \c "*string"; note that invalid field names given in this option are ignored

        <b>AbstractCsvIterator Multi-type-only Options </b>
        |!Option|!Data Type|!Description
        |\c "extended_record"|\c boolean|if @ref True "True" then get functions will use extended hash with \"type\" and \"record\" members to provide type to calling party, Default: @ref False "False"

        @note the following options separated by dashes are still supported for backwards-compatibility:
        - \c "date-format"
        - \c "ignore-empty"
        - \c "ignore-whitespace"
        - \c "header-names"
        - \c "header-lines"
        - \c "verify-columns"

        @subsection abstractcsviterator_option_field_types Option Field Types
        Fields are defined in order how the data are expected by user program. In this order are
        data returned by get functions. There are two exception, the former \c "headers" options sorts definition
        that data correspond to \c "headers" field order and the later when header names are read from Csv file header.

        <b>AbstractCsvIterator Option Field Types</b>

        A line with fewer values than the fields has an empty value for the fields after its last value.  A
        \c FIELD-VALUE-ERROR names the field, its type and the line.  An empty field of type \c "int", \c "float",
        \c "number", \c "date" or \c "bool" is refused; use \c "*int" etc for values that can be missing.

        |!Name|!Description
        |\c "bool"|the value will be converted to a \c bool: the texts that @ref Util::parse_boolean_strict() "parse_boolean_strict()" takes (\c "true", \c "on", \c "yes", \c "y" and \c "enable" or \c "false", \c "off", \c "no", \c "n" and \c "disable", in upper or lower case), \c "t" or \c "f", or a whole number in a form that \c "int" takes, where \c 0 is @ref False "False"; any other value, also an empty value, raises \c FIELD-VALUE-ERROR
        |\c "*bool"|the value will be converted to @ref nothing if empty, otherwise it will be converted to a \c bool as for \c "bool"
        |\c "int"|the value will be converted to an @ref integer "integer"; it can have every form that \c "float" takes if it is a whole number (ex: \c "1e1" is 10); a value that is not a whole number or does not fit into an integer, also an empty value, raises \c FIELD-VALUE-ERROR
        |\c "*int"|the value will be converted to @ref nothing if empty, otherwise it will be converted to an @ref integer "integer" as for \c "int"
        |\c "float"|the value will be converted to a @ref float "floating-point value" using the @ref Qore::float() function; a value that is not a number, also an empty value, raises \c FIELD-VALUE-ERROR
        |\c "*float"|the value will be converted to @ref nothing if empty, otherwise it will be converted to a @ref float "floating-point value" using the @ref Qore::float() function
        |\c "number"|the value will be converted to an @ref number "arbitrary-precision number value" using the @ref Qore::number() function; a value that is not a number, also an empty value, raises \c FIELD-VALUE-ERROR
        |\c "*number"|the value will be converted to @ref nothing if empty, otherwise it will be converted to an @ref number "arbitrary-precision number value" using the @ref Qore::number() function
        |\c "string"|(the default) the value remains a string; no transformation is done on the input data
        |\c "*string"|the value will be converted to @ref nothing if empty, otherwise, it remains a string
        |\c "date"|an empty value and a value that is not a date raise \c FIELD-VALUE-ERROR; otherwise dates are parsed directly with the @ref Qore::date() function (and therefore are tagged automatically with the current @ref time_zones "time zone"); to specify another date format, use the @ref abstractcsviterator_option_field_hash "hash format" documented below
        |\c "*date"|the value will be converted to @ref nothing if empty, otherwise dates are parsed directly with the @ref Qore::date() function (and therefore are tagged automatically with the current @ref time_zones "time zone"); to specify another date format, use the @ref abstractcsviterator_option_field_hash "hash format" documented below

        @subsection abstractcsviterator_option_field_hash Option Field Hash
        See @ref complex_example "here" for an example of using the hash field description in the @ref CsvUtil::CsvFileIterator::constructor() "constructor()".

        <b>AbstractCsvIterator Option Field Hash and Spec Hash</b>
        Field specification is provided via options \"fields\" for old-style constructor or as separate parameter in new-style constructor supporting multi-type.

        |!Key|!Value Description
        |\c "type"|one of the @ref abstractcsviterator_option_field_types "option type values" giving the field type
        |\c "format"|when used with \c "date", this is a @ref date_mask "date/time format mask" for parsing dates, when used with \c "int", \c "float", or \c "number" types, this is a number format as in @ref Qore::format_number() "format_number()"
        |\c "mask"|a mask of the @ref valuemaskintro "ValueMask" module for a \c "date", \c "int", \c "float", or \c "number" field, such as \c "DD.MM.YYYY", \c "hh:mm AM" or \c "#.##0,00 €" (see @ref valuemaskdates and @ref valuemasknumbers); the iterators read values with it and the writers write them with it, so text written with a mask is read back with the same mask as the same values; a \c "date" field's mask is a date mask or a time mask, and an \c "int" field only takes whole values; cannot be given with \c "format"; for dates the field's or the object's \c "timezone" is the time zone of a value without an offset, which a writer writes as the wall-clock time in that time zone (@since %CsvUtil 1.12)
        |\c "timezone"|used only with the \c "date" type; this value is passed to @ref Qore::TimeZone::constructor() and the resulting timezone is used to parse the date (this value overrides any default time zone for the object; use only in the rare case that date/time values from different time zones are present in different columns of the same file); for a writer, a date is written as the wall-clock time in this time zone
        |\c "code"|this is a @ref closure "closure" or @ref call_reference "call reference" that takes a single argument of the value (after formatting with any optional \c "type" formats) and returns the value that will be output for the field
        |\c "quote"|for writers only: @ref True "True" to always quote the field, @ref False "False" to quote it only if it requires quoting; overrides the \c "quote_types" writer option for the field (see @ref csvwriter_quoting) (@since %CsvUtil 1.12)

        <b>Extra AbstractCsvIterator Spec Hash Options</b>
        |!Key|!Data Type|!Value Description
        |\c value|@ref string_type "string"|the value to use to compare to input data when determining the record type; if \c "value" is defined for a field, then \c "regex" cannot be defined (for iterator only)
        |\c regex|@ref string_type "string"|the regular expression to use to apply to input data lines when determining the record type (for iterator only)
        |\c header|@ref string_type "string"|field name as defined in Csv header line. It enables remapping from Csv to own name
        |\c index|@ref int_type "int"|index of field in Csv file. It enables mapping when Csv has not header
        |\c default|@ref any_type "any"|Default output value (for writers only)

     */
    public class AbstractCsvIterator inherits Qore::AbstractIterator<hash<auto>>, private CsvHelper {
        private {
            #! valid options for the object (a hash for quick lookups of valid keys)
            const hash<string, int> Options = {
                "compat_force_empty_string": C_OPT1|C_OPT2,
                "date_format": C_OPT1|C_OPT2,
                "date-format": C_OPT1|C_OPT2,
                "encoding": C_OPT1|C_OPT2,
                "encoding_errors": C_OPT1|C_OPT2,
                "eol": C_OPT1|C_OPT2,
                "extended_record": C_OPT2,
                "fields": C_OPT1,
                "header-lines": C_OPT1|C_OPT2,
                "header_lines": C_OPT1|C_OPT2,
                "header-names": C_OPT1|C_OPT2,
                "header_names": C_OPT1|C_OPT2,
                "header_reorder": C_OPT1|C_OPT2,
                "headers": C_OPT1,
                "ignore-empty": C_OPT1|C_OPT2,
                "ignore_empty": C_OPT1|C_OPT2,
                "ignore-whitespace": C_OPT1|C_OPT2,
                "ignore_whitespace": C_OPT1|C_OPT2,
                "number_format": C_OPT1|C_OPT2,
                "quote": C_OPT1|C_OPT2,
                "quote_escape": C_OPT1|C_OPT2,
                "separator": C_OPT1|C_OPT2,
                "source_row": C_OPT1|C_OPT2,
                "timezone": C_OPT1|C_OPT2,
                "tolwr": C_OPT1|C_OPT2,
                "verify-columns": C_OPT1|C_OPT2,
                "verify_columns": C_OPT1|C_OPT2,
            };

            #! the usual texts of boolean values, so that most values need no regular expression
            const hash<string, bool> BoolValues = {
                "true": True,
                "false": False,
                "True": True,
                "False": False,
                "1": True,
                "0": False,
                # the form of PostgreSQL, which parse_boolean() does not know (qore#10419)
                "t": True,
                "f": False,
                "T": True,
                "F": False,
            };

            # field separator
            string separator = ",";

            # field content delimiter
            string quote = "\"";

            # the escape of a quote character in a quoted field in addition to doubling it; empty for RFC 4180 data
            string quote_escape = "";

            # number of header lines
            softint headerLines = 0;

            # flag to use string names from the first header row if possible
            bool headerNames = False;

            # True if empty lines should be ignored
            bool ignoreEmptyLines = True;

            # Flag to trim the field content (trim leading and trailing whitespace) from unquoted fields
            bool ignoreWhitespace = True;

            # the @ref Qore::TimeZone to use when parsing dates (default: current time zone)
            *TimeZone timezone;

            # verify the column count for every row; a row that does not match raises \c ABSTRACTCSVITERATOR-ERROR
            bool checkElementCounts = False;

            # getRecord/getValue returns extended hash
            bool extendedRecord = False;

            # force "*string" fields with no value to return an empty string rather than @ref nothing for backwards compatibility with very early versions of CsvUtil
            bool compat_force_empty_string = False;

            # read ahead flag
            bool read_ahead;

            # column count for verifying column counts
            int cc;

            # current record count for the index() method
            int rc = 0;

            # if True, add a 1-based physical starting line "source_row" field to each record (qore#9349)
            bool sourceRow = False;

            # 1-based physical line number on which the current record starts (qore#9349)
            int record_start_line = 0;

            # cached split values for the current record so multi-line records are not re-split (qore#9349)
            *list<*string> current_values;

            # to resolve record type by rules
            hash<string, hash<string, list<hash<auto>>>> m_resolve_by_rule;

            # to resolve record type by number of fields
            hash<string, list<string>> m_resolve_by_count;

            # list of idx to field transformarions, in order of spec
            hash<string, list<string>> m_resolve_by_idx;

            # fake specs based on the first non-header row
            bool fakeHeaderNames;

            #! The number of columns if the header line ends with a separator, so that the last one has no name, or 0
            /** set only if the column counts are verified (qore#10409)
            */
            int unnamed_column = 0;

            #! The offset of the last characters of a line, as many as the separator has
            int separator_offset = -1;

            #! the eol marker, if any
            *string eol;

            # data source iterator
            AbstractLineIterator lineIterator;
        }

        #! creates the AbstractCsvIterator with an option hash in single-type mode
        /**
            @param li source line iterator
            @param opts a hash of optional options; see @ref abstractcsviterator_options for more information

            @throw ABSTRACTCSVITERATOR-ERROR invalid or unknown option; invalid data type for option;
            \c "header-names" is @ref True "True" \c "headers" is also present; unknown field type; a header name
            given with the \c "headers" option has a NUL character
            @throw TZINFO-ERROR a \c "timezone" option or field attribute is an integer UTC offset of a day or more
         */
        constructor(AbstractLineIterator li, *hash<auto> opts): CsvHelper("ABSTRACTCSVITERATOR-ERROR") {
            lineIterator = li;
            processCommonOptions(opts, C_OPT1);

            if (headerNames && opts.headers)
                throw errname, sprintf("\"header_names\" is True but \"headers\" has a value (%s)",
                    DataProvider::AbstractDataProvider::getErrorValue(opts.headers));

            processSpec(getSpec1(opts.fields));

            if (opts.headers) {
                # set headers automatically from field names if not set
                prepareFieldsFromHeaders(opts.headers);
            }
        }

        #! creates the AbstractCsvIterator with an option hash in multi-type mode
        /**
            @param li source line iterator
            @param spec a hash of field and type definition; see @ref abstractcsviterator_option_field_hash for more information
            @param opts a hash of optional options; see @ref abstractcsviterator_options for more information

            @throw TZINFO-ERROR a \c "timezone" option or field attribute is an integer UTC offset of a day or more
         */
        # NOTE: when declared as *hash then always calls this constructor
        constructor(AbstractLineIterator li, hash<auto> spec, hash<auto> opts): CsvHelper("ABSTRACTCSVITERATOR-ERROR") {
            lineIterator = li;
            processCommonOptions(opts, C_OPT2);
            foreach hash<auto> i in (opts.pairIterator()) {
                switch (i.key) {
                    case "extended_record": {
                        extendedRecord = parse_boolean(i.value);
                        break;
                    }
                }
            }
            if (headerNames && isMultiType())
                throw errname, sprintf("\"header_names\" is True but multi-type is specified (%s)",
                    DataProvider::AbstractDataProvider::getErrorValue(m_specs));
            processSpec(getSpec2(spec));
            # potential prepareFieldsFromHeaders() call does not support rule adjusting
            if (headerNames && m_resolve_by_rule)
                throw errname, sprintf("\"header_names\" is True but a resolve rule is specified (%s)",
                    DataProvider::AbstractDataProvider::getErrorValue(m_specs));
        }

        #! Returns configuration information about the object
        hash<auto> getInfo() {
            return self{
                "separator", "quote", "quote_escape", "headerLines", "headerNames", "ignoreEmptyLines",
                "ignoreWhitespace",
                "checkElementCounts", "extendedRecord", "compat_force_empty_string", "read_ahead",
            } + (timezone
                ? {
                    "timezone": timezone.region(),
                } : NOTHING);
        }

        #! process common options and and assing internal fields
        private processCommonOptions(*hash<auto> opts, int C_OPTx) {
            foreach hash<auto> i in (opts.pairIterator()) {
                if (!exists Options.(i.key) || ((Options.(i.key) & C_OPTx) == 0))
                    throw errname, sprintf("unknown option %s passed to AbstractCsvIterator::constructor() (valid options: %y)", DataProvider::AbstractDataProvider::getErrorName(i.key), (select Options.keys(), (Options.$1 & C_OPTx) != 0));
                string key = i.key;
                if (key == "date-format") {
                    key = "date_format";
                }
                switch (key) {
                    case "compat_force_empty_string": {
                        compat_force_empty_string = parse_boolean(i.value);
                        break;
                    }
                    case "date_format":
                    case "quote":
                    case "quote_escape":
                    case "separator":
                    case "eol":
                    case "number_format": {
                        if (i.value.typeCode() != NT_STRING)
                            throw errname, sprintf("expecting a string value to option %s; got %s (type %s) instead", DataProvider::AbstractDataProvider::getErrorName(i.key), DataProvider::AbstractDataProvider::getErrorValue(i.value), i.value.type());
                        if (key == "number_format") {
                            checkNumberFormat(i.value, "option \"number_format\"");
                        } else if (key == "separator") {
                            separator_offset = -i.value.length();
                        }
                        self{key} = i.value;
                        break;
                    }
                    case "ignore-empty":
                    case "ignore_empty": {
                        ignoreEmptyLines = parse_boolean(i.value);
                        break;
                    }
                    case "ignore-whitespace":
                    case "ignore_whitespace": {
                        ignoreWhitespace = parse_boolean(i.value);
                        break;
                    }
                    case "verify-columns":
                    case "verify_columns": {
                        checkElementCounts = parse_boolean(i.value);
                        break;
                    }
                    case "header-lines":
                    case "header_lines": {
                        try {
                            headerLines = i.value;
                        } catch (hash<ExceptionInfo> ex) {
                            throw errname, sprintf("expecting integer value or a value that can be converted to an integer for option %s; got %s (type %s) instead", DataProvider::AbstractDataProvider::getErrorName(i.key), DataProvider::AbstractDataProvider::getErrorValue(i.value), i.value.type());
                        }
                        break;
                    }
                    case "header-names":
                    case "header_names": {
                        headerNames = parse_boolean(i.value);
                        break;
                    }
                    case "header_reorder":
                        headerReorder = parse_boolean(i.value);
                        break;
                    case "timezone": {
                        timezone = new TimeZone(i.value);
                        break;
                    }
                    case "tolwr": {
                        tolwr = parse_boolean(i.value);
                        break;
                    }
                    case "source_row": {
                        sourceRow = parse_boolean(i.value);
                        break;
                    }
                }
            }
            # assume one header line if header-names is set
            if (headerNames && !headerLines) {
                headerLines = 1;
            }
        }

        #! process specification and assing internal data for resolving
        private processSpec(hash<auto> spec) {
            m_specs           = spec;

            m_resolve_by_rule = {};
            m_resolve_by_count = {};
            m_resolve_by_idx = {};
            fakeHeaderNames = False;

            # setup type resolving from spec
            foreach string k in (keys m_specs) {
                if (m_specs{k}.typeCode() != NT_HASH)
                    throw errname, sprintf("expecting a record description hash assigned to record key %s; got type "
                        "%y instead (value: %s)", DataProvider::AbstractDataProvider::getErrorName(k),
                        m_specs{k}.type(), DataProvider::AbstractDataProvider::getErrorValue(m_specs{k}));

                list<hash<auto>> rec_rule = ();
                m_resolve_by_idx{k} = ();
                foreach string c in (keys m_specs{k}) {
                    hash<auto> fld_rule;
                    if (exists m_specs{k}{c}.regex) {
                        if (exists m_specs{k}{c}.value) {
                            throw errname, sprintf("Both value and regex used in field rule for field %s, record: %s",
                                DataProvider::AbstractDataProvider::getErrorName(c),
                                DataProvider::AbstractDataProvider::getErrorName(k));
                        }
                        fld_rule.regex = m_specs{k}{c}.regex;
                    } else if (exists m_specs{k}{c}.value) {
                        fld_rule.value = m_specs{k}{c}.value;
                    }
                    if (fld_rule) {
                        fld_rule.idx = m_specs{k}{c}.idx;
                        rec_rule += fld_rule;
                    }
                    push m_resolve_by_idx{k}, c;
                }
                int cnt = m_specs{k}.size();
                if (rec_rule) {
                    # filter specified
                    m_resolve_by_rule{cnt}{k} = rec_rule;
                } else {
                    # no spec filter, check potential conflict later
                    if (!m_resolve_by_count{cnt}) {
                        m_resolve_by_count{cnt} = ();
                    }
                    m_resolve_by_count{cnt} += k;
                }
            }
            checkSourceRowCollision();
        }

        #! Refuses enabling source_row when the input already defines a "source_row" column/field
        private checkSourceRowCollision() {
            if (!sourceRow) {
                return;
            }
            foreach hash<auto> i in (m_specs.pairIterator()) {
                if (i.value.hasKey("source_row")) {
                    throw errname, "cannot enable the \"source_row\" option: input already contains a "
                        "column/field named \"source_row\"";
                }
            }
        }

        #! match headers provided at csv header or in options, never called for multi-type because header_names is False
        private prepareFieldsFromHeaders(*list<auto> headers) {
            # add missing m_specs from headers
            string k = m_specs.firstKey();
            if (m_specs{k}) {
                # the count is that of the fields, or one more for the last column of a header read before
                foreach string cnt in (keys m_resolve_by_count) {
                    m_resolve_by_count{cnt} = select m_resolve_by_count{cnt}, $1 != k;
                }
            }
            m_resolve_by_idx{k} = adjustFieldsFromHeaders(k, headers, True);

            int cnt = unnamed_column ? unnamed_column : headers.size();
            if (!m_resolve_by_count{cnt}) {
                m_resolve_by_count{cnt} = ();
            }
            push m_resolve_by_count{cnt}, k;
            checkSourceRowCollision();
        }

        bool valid() {
            return lineIterator.valid();
        }

        #! Moves the current line / record position to the next line / record; returns @ref False if there are no more lines to iterate
        /** This method will return @ref True again after it returns @ref False once if the file being iterated has data that can be iterated, otherwise it will always return @ref False. The iterator object should not be used to retrieve a value after this method returns @ref False.
            @return @ref False if there are no lines / records to iterate (in which case the iterator object is invalid and should not be used); @ref True if successful (meaning that the iterator object is valid)

            @throw ABSTRACTCSVITERATOR-ERROR a header name has a NUL character, which cannot be the key of a field in a
            record

            @note that if headers are not given as an option to the constructor, then they are detected and set the first time AbstractCsvIterator::next() is run on a file (see @ref getHeaders())
         */
        bool next() {
            # try to parse any header and skip to data if we haven't started iterating yet
            if (!valid()) {
                if (headerLines) {
                    if (headerNames) {
                        # return False if there is no data to iterate
                        if (!lineIterator.next())
                            return False;

                        record_start_line = lineIterator.index();
                        unnamed_column = 0;
                        list<*string> l = getLineAndSplit();
                        if (!l)
                            return False;
                        # the column after a separator at the end of the header line is counted, but it has no name
                        # and is no field
                        if (checkElementCounts && endsWithSeparator()) {
                            unnamed_column = l.size();
                            pop l;
                        }
                        prepareFieldsFromHeaders(l);
                    }
                    # skip the rest of the header rows
                    while (lineNumber() < headerLines) {
                        if (!lineIterator.next())
                            return False;
                    }
                }
            }
            bool b;
            if (read_ahead) {
                read_ahead = False;
                return True;
            } else {
                remove current_values;
                b = lineIterator.next();
            }
            if (b) {
                # skip empty lines
                if (ignoreEmptyLines) {
                    while (b && (lineIterator.getValue().empty())) {
                        b = lineIterator.next();
                    }
                }

                if (b) {
                    # capture the 1-based physical line where this record starts before any multi-line split
                    record_start_line = lineIterator.index();
                }

                # generate fake header names with index positions if no header data is already available, note: multi-type has headers
                if (b && (!m_specs || (m_specs.size() == 1 && exists m_specs{CSV_TYPE_SINGLE} && m_specs{CSV_TYPE_SINGLE}.size() == 0))) {
                    list<*string> l = getCurrentSplitLine();
                    list<string> h = ();
                    map h += string($#), l;
                    prepareFieldsFromHeaders(h);
                    fakeHeaderNames = True;
                }
            }

            if (b) {
                ++rc;
            } else {
                rc = 0;
                record_start_line = 0;
                remove current_values;
            }

            return b;
        }

        #! Reads a single row without moving the index position
        /** this method can be used to read headers for example without reading any data
        */
        peek() {
            if (!read_ahead) {
                read_ahead = next();
            }
        }

        #! Returns the given column value for the current row
        /** @param name the name of the field (header name) in record

            @return the value of the given header for the current record

            @throw INVALID-ITERATOR this error is thrown if the iterator is invalid; make sure that the next() method returns True before calling this method
            @throw ABSTRACTCSVITERATOR-FIELD-ERROR invalid or unknown field name given
         */
        auto memberGate(string name) {
            hash h = getRecord(True);
            if (!h.record.hasKey(name))
                throw "ABSTRACTCSVITERATOR-FIELD-ERROR", sprintf("the requested header %s does not exist (known "
                    "headers: %s)", DataProvider::AbstractDataProvider::getErrorName(name),
                    DataProvider::AbstractDataProvider::getErrorNames(keys m_specs{h.type} ?? ()));

            return h.record{name};
        }

        #! Returns the current record as a hash
        /** @par Example:
            @code{.py}
hash h = i.getValue();
            @endcode

            @return the current record as a hash; when the \c "extended_record" option is set, then the return value is a hash with the following keys:
            - \c "type": the record type
            - \c "record": a hash of the current record

            @throw INVALID-ITERATOR this error is thrown if the iterator is invalid; make sure that the next() method returns True before calling this method
         */
        hash<auto> getValue() {
            return getRecord();
        }

        #! Returns the current record as a hash
        /** @par Example:
            @code{.py}
hash h = i.getRecord();
            @endcode

            @param extended specifies if result is an extended hash including \c "type" and \c "record".

            @return the current record as a hash; if \a extended is @ref True, then the return value is a hash with the following keys:
            - \c "type": the record type
            - \c "record": a hash of the current record

            @throw INVALID-ITERATOR this error is thrown if the iterator is invalid; make sure that the next() method returns @ref True before calling this method
         */
        hash<auto> getRecord(bool extended) {
            hash<auto> h = parseLine();
            if (extended) {
                return ("type": h.type, "record": h.spec_fields);
            } else {
                return h.spec_fields;
            }
        }

        #! Returns the current record as a hash
        /** @par Example:
            @code{.py}
hash h = i.getRecord();
            @endcode

            @return the current record as a hash; when the \c "extended_record" option is set, then the return value is a hash with the following keys:
            - \c "type": the record type
            - \c "record": a hash of the current record

            @throw INVALID-ITERATOR this error is thrown if the iterator is invalid; make sure that the next() method returns @ref True before calling this method
         */
        hash<auto> getRecord() {
            return getRecord(extendedRecord);
        }

        #! Returns the current record as a list
        /** @par Example:
            @code{.py}
list l = i.getRecordList();
            @endcode

            When \"extended_record\" option is set then result is extended hash including \"type\" and \"record\".
            @return the current record as a list of field values; when the \c "extended_record" option is set, then the return value is a hash with the following keys:
            - \c "type": the record type
            - \c "record": a list of field values for the current record

            @throw INVALID-ITERATOR this error is thrown if the iterator is invalid; make sure that the next() method returns True before calling this method
         */
        auto getRecordList() {
            hash<auto> h = parseLine();
            if (extendedRecord) {
                return ("type": h.type, "record": h.all_fields);
            } else {
                return h.all_fields;
            }
        }

        #! Returns the current separator string
        /** @par Example:
            @code{.py}
string sep = i.getSeparator();
            @endcode

            @return the current separator string
         */
        string getSeparator() {
            return separator;
        }

        #! Returns the current quote string
        /** @par Example:
            @code{.py}
string quote = i.getQuote();
            @endcode

            @return the current quote string
         */
        string getQuote() {
            return quote;
        }

        #! Returns the escape of a quote character in a quoted field, in addition to doubling it
        /** @par Example:
            @code{.py}
string quote_escape = i.getQuoteEscape();
            @endcode

            @return the \c "quote_escape" option; an empty string (the default) if a quote character in a quoted field
            is only escaped by doubling it, as in RFC 4180 CSV data

            @since %CsvUtil 1.12
         */
        string getQuoteEscape() {
            return quote_escape;
        }

        #! Returns the description of the record type, if any
        *hash<string, AbstractDataField> getRecordType() {
            *hash<string, AbstractDataField> rv = CsvHelper::getRecordType();
            if (sourceRow) {
                if (!rv) {
                    rv = {};
                }
                rv.source_row = new QoreDataField("source_row",
                    "The 1-based physical line number on which the record starts in the input (differs from the "
                    "record sequence number when title, header, blank, or multi-line quoted rows are present)",
                    AbstractDataProviderType::get(IntType));
            }
            return rv;
        }

        #! Returns the current record headers or @ref nothing if no headers have been detected or saved yet
        /** @par Example:
            @code{.py}
*list l = i.getHeaders();
            @endcode

            @note if headers are not saved against the object in the @ref constructor(), then they are written to the object after the first call to @ref next()
         */
        *list<string> getHeaders() {
            return getHeaders(m_specs.firstKey());  # single-type
        }

        #! Returns a list of headers for the given record or @ref nothing if the record is not recognized
        /** @par Example:
            @code{.py}
*list l = i.getHeaders(my_type);
            @endcode
         */
        *list<string> getHeaders(string type) {
            return map ($1.value.header), m_specs{type}.pairIterator();
        }

        #! Returns the row index being iterated, which does not necessarily correspond to the line number when there are header rows and blank lines are skipped
        /** @par Example:
            @code{.py}
int index = i.index();
            @endcode

            @return the row index being iterated, which does not necessarily correspond to the line number when there are header rows and blank lines are skipped

            @see lineNumber()

            @since %CsvUtil 1.1
        */
        int index() {
            return rc;
        }

        #! Returns the current iterator line number in the file (the first line is line 1) or 0 if not pointing at a valid element
        /** @par Example:
            @code{.py}
while (i.next()) {
    printf("+ line %d: %y\n", i.lineNumber(), i.getValue());
}
            @endcode

            @return returns the current iterator line number in the data (the first line is line 1) or 0 if not pointing at a valid element

            @see index()

            @since %CsvUtil 1.1
        */
        int lineNumber() {
            return lineIterator.index();
        }

        #! Returns the current line 'as it is', i.e. the original string
        /** @par Example:
            @code{.py}
                string s = i.getRawLine();
            @endcode

            @return the current raw line, i.e. the original string before parsing

            @since %CsvUtil 1.6.3
        */
        string getRawLine() {
            return lineIterator.getValue();
        }

        #! Returns the list of raw string values of the current line
        /** @par Example:
            @code{.py}
                list<*string> l = i.getRawLineValues();
            @endcode

            @return the list of raw string values of the current line. Parsing is done only
                to split the fields but not to intrepret their contents according to their types.

            @since %CsvUtil 1.6.3
        */
        list<*string> getRawLineValues() {
            return getRawLine().split(separator, quote, ignoreWhitespace, False, quote_escape);
        }

        #! Returns the value without the separators of the given number format, so that its digits can be checked
        /** @param val the value
            @param fmt a number format: the thousands separator, optionally followed by the decimal separator and the
            number of decimals (ex: \c ".," or \c ".,2"); the format can have only the thousands separator
        */
        private static string removeNumberSeparators(string val, string fmt) {
            for (int i = 0; i < 2 && i < fmt.length(); ++i) {
                val = replace(val, fmt[i], "");
            }
            return val;
        }

        #! Returns False if the separators of a value are not where the given number format puts them
        /** The last group before the decimal separator, the exponent or the end has three digits and every other group
            one to three, so that a value in another format, such as \c "1.5" with the format \c ".,", is not taken as
            15

            @param val the value
            @param fmt a number format: the thousands separator, optionally followed by the decimal separator and the
            number of decimals (ex: \c ".," or \c ".,2")

            @return True if the value has no thousands separator or only such groups, and at most one decimal separator

            @since %CsvUtil 1.18
        */
        private static bool hasValidGroups(string val, string fmt) {
            string sep = fmt[0];
            # with more than one decimal separator, only the start of the value would be read
            if (fmt.length() > 1) {
                int pos = val.find(fmt[1]);
                if (pos >= 0 && val.find(fmt[1], pos + 1) >= 0) {
                    return False;
                }
            }
            if (val.find(sep) < 0) {
                return True;
            }
            # a space can be the separator
            string num = trim(val);
            if (fmt.length() > 1) {
                int pos = num.find(fmt[1]);
                if (pos >= 0) {
                    if (num.find(sep, pos) >= 0) {
                        return False;
                    }
                    num = num.substr(0, pos);
                }
            }
            num =~ s/^[+-]//;
            num =~ s/[eE].*$//;
            # the length of the group that ends before each separator, from the last one
            int end = num.length();
            int pos = num.rfind(sep);
            if (pos >= 0 && end - pos != 4) {
                return False;
            }
            while (pos >= 0) {
                end = pos;
                pos = end ? num.rfind(sep, end - 1) : -1;
                int len = end - pos - 1;
                if (len < 1 || len > 3) {
                    return False;
                }
            }
            return True;
        }

        #! Returns the value of a \c "bool" field
        /** @param type the field type for the exception
            @param val the value; a text that is no boolean value is not taken as @ref False "False", and a whole number
            is read in every form that \c "int" takes

            @throw FIELD-VALUE-ERROR the value is no boolean value
        */
        private static bool parseBool(string type, string val) {
            *bool b = parse_boolean_strict(val);
            if (exists b) {
                return b;
            }
            if (!is_int(val)) {
                throw "FIELD-VALUE-ERROR", sprintf("invalid %s value: %s", type,
                    DataProvider::AbstractDataProvider::getErrorValue(val));
            }
            return number(val) != 0;
        }

        #! Returns the description of the error for a value of a \c "date" field that is no date
        /** @param reason the description of the error of the conversion
            @param name the name of the field
            @param type the type of the field
            @param val the value
        */
        private string getDateError(string reason, string name, string type, *string val) {
            return sprintf("field %s of type %y on line %d: invalid date value: %s: %s",
                DataProvider::AbstractDataProvider::getErrorName(name), type, lineNumber(),
                DataProvider::AbstractDataProvider::getErrorValue(val), reason);
        }

        #! Returns the value of an \c "int" field
        /** @param type the field type for the exception
            @param val the value: without a number format, a whole number in every form that \c "float" takes (ex:
            \c "1e1", which is 10)
            @param fmt the number format, if any; only its thousands separator is removed, and only digits may remain,
            as a value with the decimal separator is not an integer

            @throw FIELD-VALUE-ERROR the value is no whole number, or it does not fit into an integer
        */
        private static int parseInt(string type, string val, *string fmt) {
            string num = fmt ? replace(val, fmt[0], "") : val;
            if (is_int(num, True) && (!fmt || hasValidGroups(val, fmt))) {
                int rv = int(num);
                # the largest and the smallest integer are also the results for values out of range
                if (rv != 9223372036854775807 && rv != -9223372036854775807 - 1) {
                    return rv;
                }
            } else if (fmt || !is_int(num)) {
                throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
            }
            return parseLargeInt(type, val, num);
        }

        #! Returns the value of an \c "int" field that is large or not written with digits only
        /** @param type the field type for the exception
            @param val the value for the exception
            @param num the text of a whole number, without thousands separators

            @throw FIELD-VALUE-ERROR the value does not fit into an integer, or it has decimals
        */
        private static int parseLargeInt(string type, string val, string num) {
            number n = number(num);
            int rv = n.toInt();
            if (n == rv) {
                return rv;
            }
            if (abs(n) < 9223372036854775807) {
                throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
            }
            throw "FIELD-VALUE-ERROR", sprintf("%s value out of range: %s", type,
                DataProvider::AbstractDataProvider::getErrorValue(val));
        }

        #! Returns the description of the error for a value that is not of the type of its field
        private static string getInvalidValueError(string type, *string val) {
            return sprintf("invalid %s value: %s", type, DataProvider::AbstractDataProvider::getErrorValue(val));
        }

        private auto handleType(hash<auto> fh, *string val) {
            auto rv;
            string type = fh.type;
            # if it's an "or nothing" type and there is no value, then return nothing
            if (type =~ /^\*/) {
                if (val.empty()) {
                    # see if the "compat force empty string" option is set (either local or global)
                    if ((global_compat_force_empty_string || compat_force_empty_string) && type == "*string") {
                        return "";
                    }
                    return NOTHING;
                }
                splice type, 0, 1;
            }

            # an empty value, and the fields after the last value of a line with fewer values than the fields, have
            # no value; a field of these types that is not optional needs one (qore#7935, qore#10410, qore#10411)
            if (val.empty() && (type == "int" || type == "float" || type == "number" || type == "date"
                || type == "bool")) {
                throw "FIELD-VALUE-ERROR", sprintf("no %s value", type);
            }

            # a value read with a ValueMask mask
            if (exists fh.mask) {
                return handleMask(fh, type, val);
            }

            switch (type) {
                case "int": {
                    *string fmt = fh.format ?? number_format;
                    # most values: only digits, and too few of them for a value out of range
                    rv = !fmt && val.length() < 19 && is_int(val, True) ? int(val) : parseInt(type, val, fmt);
                    break;
                }
                case "float": {
                    *string fmt = fh.format ?? number_format;
                    if (fmt) {
                        # check for invalid chars
                        string tmp = removeNumberSeparators(val, fmt);
                        if (!is_float(tmp) || !hasValidGroups(val, fmt)) {
                            throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
                        }
                        rv = parse_float(val, fmt);
                    }
                    else {
                        if (!is_float(val))
                            throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
                        rv = float(val);
                    }
                    break;
                }
                case "number": {
                    *string fmt = fh.format ?? number_format;
                    if (fmt) {
                        # check for invalid chars
                        string tmp = removeNumberSeparators(val, fmt);
                        if (!is_number(tmp) || !hasValidGroups(val, fmt)) {
                            throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
                        }
                        rv = parse_number(val, fmt);
                    }
                    else {
                        if (!is_number(val))
                            throw "FIELD-VALUE-ERROR", getInvalidValueError(type, val);
                        rv = number(val);
                    }
                    break;
                }
                case "date": {
                    TimeZone tz;
                    if (fh.timezone)
                        tz = fh.timezone;
                    else if (timezone)
                        tz = timezone;
                    *string fmt = fh.format ?? date_format;
                    if (fmt)
                        rv = tz ? tz.date(val, fmt) : date(val, fmt);
                    else
                        rv = tz ? tz.date(val) : date(val);
                    break;
                }
                case "bool": {
                    rv = BoolValues{val} ?? parseBool(type, val);
                    break;
                }
                default:
                    # an empty last field of a "string" field, which the split drops
                    rv = val ?? getEmptyLastField(fh.idx);
                    break;
            }

            return rv;
        }

        #! Returns an empty string for an empty field after a separator at the end of the line
        /** @param idx the index of a field without a value

            @return an empty string if the line has the field, or @ref nothing if it ends before it
        */
        private *string getEmptyLastField(int idx) {
            return idx == getCurrentSplitLine().size() && endsWithSeparator() ? "" : NOTHING;
        }

        #! Returns a value read with the \c "mask" attribute of its field
        /** @param fh the field description
            @param type the field type without the optional \c "*" prefix
            @param val the value

            @throw FIELD-VALUE-ERROR the value does not fit the mask, or an \c "int" value has decimals
        */
        private auto handleMask(hash<auto> fh, string type, *string val) {
            if (type == "date") {
                *TimeZone tz = fh.timezone ?? timezone;
                *date rv = tz
                    ? ValueMask::parseDate(val, fh.mask, tz, fh.mask_kind)
                    : ValueMask::parseDate(val, fh.mask, NOTHING, fh.mask_kind);
                if (!exists rv) {
                    throw "FIELD-VALUE-ERROR", sprintf("invalid %s value: %s does not fit the mask %y", type,
                        DataProvider::AbstractDataProvider::getErrorValue(val), fh.mask);
                }
                return rv;
            }
            *number rv = ValueMask::parseNumber(val ?? "", fh.mask);
            if (!exists rv) {
                throw "FIELD-VALUE-ERROR", sprintf("invalid %s value: %s does not fit the mask %y", type,
                    DataProvider::AbstractDataProvider::getErrorValue(val), fh.mask);
            }
            switch (type) {
                case "int":
                    if (rv != rv.toInt()) {
                        throw "FIELD-VALUE-ERROR", sprintf("invalid %s value: %s does not fit the mask %y as a whole "
                            "number", type, DataProvider::AbstractDataProvider::getErrorValue(val), fh.mask);
                    }
                    return rv.toInt();
                case "float":
                    return float(rv);
            }
            return rv;
        }

        #! Read line split by separator/quote into list
        /** An empty field after a separator at the end of the line is in the list only if the column counts are
            verified: the split drops it, and a line without it has the wrong count (qore#10409)
        */
        private list<*string> getLineAndSplit() {
            if (!checkElementCounts) {
                return lineIterator.getSplitLine(separator, quote, eol, ignoreWhitespace, quote_escape);
            }
            list<*string> l = lineIterator.getSplitLine(separator, quote, eol, ignoreWhitespace, quote_escape);
            if (lineIterator.getValue().substr(separator_offset) == separator && endsWithSeparator()) {
                push l, "";
            }
            if (unnamed_column && l.size() == unnamed_column && !l.last().empty()) {
                throw errname, sprintf("The last column on line %d has a value, but no name in the header (record: %s)",
                    lineNumber(), DataProvider::AbstractDataProvider::getErrorValue(l));
            }
            return l;
        }

        #! Returns True if the current record ends with a separator, so that an empty field without quotes follows it
        private bool endsWithSeparator() {
            string line = lineIterator.getValue();
            if (line.substr(separator_offset) != separator) {
                return False;
            }
            if (separator_offset == -1) {
                return True;
            }
            # the end of the line can be the end of a field and a part of a separator: with ";;", the line "1;;;" has
            # the fields "1" and ";"; the last line of a record with several lines starts in a quoted field
            if (lineIterator.index() != record_start_line) {
                line = quote + line;
            }
            return line.split(separator, quote, ignoreWhitespace, True, quote_escape).size()
                > line.split(separator, quote, ignoreWhitespace, False, quote_escape).size();
        }

        #! Returns cached split fields for the current record, splitting once on demand
        private list<*string> getCurrentSplitLine() {
            if (!exists current_values) {
                current_values = getLineAndSplit();
            }
            return current_values;
        }

        #! Identify a fixed-length line type using identifyTypeImpl(); may be overridden if necessary.
        /**
            @param rec Input line record to be identified

            @return the name of the record corresponding to the input line

            @throw ABSTRACTCSVITERATOR-ERROR input line cannot be matched to a known record
        */
        string identifyType(list<auto> rec) {
            *string type = identifyTypeImpl(rec);
            if (type != CSV_TYPE_UNKNOWN) {
                if (!type)
                    throw errname, sprintf("The input line could not be identified: %s",
                        DataProvider::AbstractDataProvider::getErrorValue(rec));
                if (!m_specs.hasKey(type))
                    throw errname, sprintf("Line identified to be of type %y that is not present in the spec: %s", type,
                        DataProvider::AbstractDataProvider::getErrorValue(rec));
            }
            return type;
        }

        #! Identify a input record, given the raw line string. This method performs a lookup to a precalculated table based on number of records (see constructor()). In case different criteria are needed, eg. when two line types in a spec have the same record number and no unique resolving rule are specified, this method needs to be overridden, otherwise it will throw an exception because the precalculated mapping will be empty.
        /**
            @param rec Input line record to be identified

            @return the record name or @ref nothing if the input cannot be matched

            @throw ABSTRACTCSVITERATOR-ERROR input line cannot be matched to a known record
        */
        private *string identifyTypeImpl(list<auto> rec) {
            *string rv;
            int cnt = rec.size();
            if (!m_resolve_by_rule{cnt} && !m_resolve_by_count{cnt} && checkElementCounts)
                throw errname, sprintf("Line of unexpected field count %d found; known counts: %y (record: %s)", cnt,
                    sort(map ($1.toInt()), keys (m_resolve_by_rule + m_resolve_by_count)),
                    DataProvider::AbstractDataProvider::getErrorValue(rec));

            if (m_resolve_by_rule{cnt}) {
                # try match type by filter spec
                foreach string k in (keys m_resolve_by_rule{cnt}) {
                    list rec_rule = m_resolve_by_rule{cnt}{k};
                    bool found = True;  # flt has always at least one item
                    foreach hash fld_rule in (rec_rule) {
                        if (exists fld_rule.regex) {
                            # we do not limit regex to field length to support multi field regex
                            if (!rec[fld_rule.idx].regex(fld_rule.regex)) {
                                found = False;
                                break;
                            }
                        } else {
                            if (fld_rule.value.typeCode() == NT_INT) {
                                # special care about int type,  0 == "000" should evaluate as True
                                if (!rec[fld_rule.idx].intp() || rec[fld_rule.idx].toInt() != fld_rule.value) {
                                    found = False;
                                    break;
                                }
                            } else {
                                if (rec[fld_rule.idx] != fld_rule.value) {
                                    found = False;
                                    break;
                                }
                            }
                        }
                    }
                    if (found) {
                        rv = k;
                        break;
                    }
                }
            }
            if (!rv && m_resolve_by_count{cnt}) {
                if (m_resolve_by_count{cnt}.size() == 1) {
                    rv = m_resolve_by_count{cnt}[0];
                }
                if (m_resolve_by_count{cnt}.size() > 1)
                    throw errname, sprintf("Line with recourd count %d was not automatically matched since the "
                        "following records have this length: %s; you need to provide your own identifyTypeImpl() "
                        "method or specify rules (record: %s)", cnt,
                        DataProvider::AbstractDataProvider::getErrorValue(m_resolve_by_count{cnt}),
                        DataProvider::AbstractDataProvider::getErrorValue(rec));
            }
            if (!rv && !fakeHeaderNames && m_specs.size() == 1 && exists m_specs{CSV_TYPE_SINGLE}) {
                # where there is only one type then process it, e.g. when optional fields are not mentioned at the end of line
                rv = CSV_TYPE_SINGLE;
            }
            if (!rv && !checkElementCounts) {
                rv = CSV_TYPE_UNKNOWN;
            }
            return rv;
        }

        #! Parses a line in the file and returns a processed list of the fields
        private hash<auto> parseLine() {
            list<*string> values = getCurrentSplitLine();
            string type = identifyType(values);
            hash<auto> r;
            list<auto> l;
            if (type == CSV_TYPE_UNKNOWN) {
                r += map {$#: $1}, values;
                l = values;
            } else {
                foreach string f in (m_resolve_by_idx{type}) {
                    # cherry-pick well-known fields
                    hash<auto> fh = m_specs{type}{f};
                    auto val = values[fh.idx];

                    # first apply type transformations; an invalid value is an error of its field and line
                    try {
                        val = handleType(fh, val);
                    } catch (hash<ExceptionInfo> ex) {
                        if (ex.err == "FIELD-VALUE-ERROR") {
                            throw ex.err, sprintf("field %s of type %y on line %d: %s",
                                DataProvider::AbstractDataProvider::getErrorName(f), fh.type, lineNumber(),
                                ex.desc),
                                ex.arg;
                        }
                        # a text that is no date (qore#10419)
                        if (ex.err == "INVALID-DATE") {
                            throw "FIELD-VALUE-ERROR", getDateError(ex.desc, f, fh.type, val), ex.arg;
                        }
                        rethrow;
                    }

                    # execute any callable value on the processed value
                    if (fh.code) {
                        val = fh.code(val);
                    }
                    r{f} = val;
                    push l, val;
                }
            }
            if (sourceRow) {
                r.source_row = record_start_line;
            }
            return ("type": type, "spec_fields": r, "all_fields": l);
        }
    } # AbstractCsvIterator class
} # CsvUtil namespace
