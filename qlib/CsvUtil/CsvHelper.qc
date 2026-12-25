# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore CsvHelper class definition

/*  CsvHelper.qm Copyright 2012 - 2026 Qore Technologies, s.r.o.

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

class CsvHelper {
    private {
        const int C_OPT1 = 0x1;
        const int C_OPT2 = 0x2;
        #! supported type codes (hash for quick lookups)
        const hash<string, bool> Types = {
            "bool": True,
            "*bool": True,
            "int": True,
            "*int": True,
            "float": True,
            "*float": True,
            "number": True,
            "*number": True,
            "string": True,
            "*string": True,
            "date": True,
            "*date": True,
        };

        #! field types (without the optional \c "*" prefix) that take a number format in the \c "format" attribute
        const NumberFormatTypes = {
            "int": True,
            "float": True,
            "number": True,
        };

        #! supported field description attribute codes
        const list<string> FieldAttrs = ("type", "format", "mask", "timezone", "code", "header");

        #! flag to convert all header names to lower case
        bool tolwr = False;

        #! default date->string format
        string date_format;

        #! default {int|float|number}->string format
        string number_format;

        #! hash of field information (types, formats, and possible code), hash key = column name or number (starting with 0)
        hash m_specs;

        #! the exeption \c "err" string
        string errname;

        # reorder data according headers set by options.headers or read from CsvHeader
        bool headerReorder = True;
    }

    #! @param n_errname class name used in exception to identify class
    constructor (string n_errname) {
        errname = n_errname;
    }

    #! Returns the description of the record type, if any
    *hash<string, AbstractDataField> getRecordType() {
        return map {
            $1.key: new QoreDataField($1.key, NOTHING, CsvHelper::getFieldDataType($1.value.type)),
        }, m_specs.firstValue().pairIterator();
    }

    #! Returns the data type of a field with the given type name
    /** The name and the type are in variables with a type of their own: a call with a value of any type is resolved at
        run time and is refused if the calling code cannot use reflection (qore#9939).
    */
    private static AbstractDataProviderType getFieldDataType(*string type_name) {
        string name = OptimalQoreSoftDataTypeMap{type_name} ?? "string";
        Type type(name);
        return AbstractDataProviderType::get(type.getOrNothingType());
    }

    #! returns True if specification hash defines more types
    private bool isMultiType() {
        return m_specs && m_specs.size() > 1;
    }

    #! Checks a number format
    /** A number format, as for @ref Qore::format_number() "format_number()" and
        @ref Qore::parse_number() "parse_number()", is the thousands separator (\c "?" for none), optionally followed by the decimal separator,
        optionally followed by one or more digits giving the number of decimals for output (ex: \c ".", \c ".,",
        \c ".,2").  The separators are different characters that are not digits or signs.

        @param fmt the number format
        @param what a description of where the format was given, for the error message

        @throw <errname> the number format is invalid
    */
    private checkNumberFormat(string fmt, string what) {
        string err;
        # a string that is not valid in its encoding is refused before its length is taken, which would raise
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(fmt)) {
            err = "it is not valid in its encoding";
        } else if (!fmt.length()) {
            err = "it is empty";
        } else if (fmt[0] =~ /^[0-9+-]$/ || (fmt.length() > 1 && fmt[1] =~ /^[0-9+-]$/)) {
            err = "a separator cannot be a digit or a sign";
        } else if (fmt.length() > 1 && fmt[0] == fmt[1]) {
            err = "the thousands and decimal separators are the same";
        } else if (fmt.length() > 2 && fmt.substr(2) !~ /^[0-9]+$/) {
            err = "the number of decimals after the separators must be digits";
        }
        if (err) {
            throw errname, sprintf("invalid number format %s in %s: %s; expecting the thousands separator, optionally "
                "followed by the decimal separator and the number of decimals (ex: \".,2\")",
                DataProvider::AbstractDataProvider::getErrorValue(fmt), what, err);
        }
    }

    #! Checks the \c "mask" attribute of a field description
    /** @param h the field description
        @param fld_errs the error prefix
        @param key the field name
        @param base_type the type of the field without the optional \c "*" prefix

        @return the kind of mask of a date field: \c "date" or \c "time"; nothing for a number field

        @throw errname the field type does not take a mask, the field also has a \c "format" attribute, or the mask
        is not valid for the field type
    */
    private *string checkMask(hash<auto> h, string fld_errs, string key, string base_type) {
        # the field name as an error writes it, and a mask that is not valid in its encoding is refused before it is
        # parsed, which would raise (qore#9006)
        string fname = DataProvider::AbstractDataProvider::getErrorName(key);
        if (exists h.format) {
            throw errname, sprintf("%s: field %s has both the \"format\" and the \"mask\" attributes; only one of "
                "the \"format\" and \"mask\" attributes can be given", fld_errs, fname);
        }
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(h.mask)) {
            throw errname, sprintf("%s: the \"mask\" attribute of field %s: the mask is not valid in its encoding",
                fld_errs, fname);
        }
        if (NumberFormatTypes{base_type}) {
            if (*string issue = ValueMask::maskIssueText(h.mask, "number")) {
                throw errname, sprintf("%s: the \"mask\" attribute of field %s: %s", fld_errs, fname, issue);
            }
            return;
        }
        if (base_type != "date") {
            throw errname, sprintf("%s: field %s is type %y, but the \"mask\" attribute was also given, which is "
                "only valid for \"date\", \"int\", \"float\", and \"number\" fields", fld_errs, fname, h.type);
        }
        # a date field's mask is a date mask or a time mask
        if (ValueMask::maskIssue(h.mask, "time")) {
            if (*string issue = ValueMask::maskIssueText(h.mask, "date")) {
                throw errname, sprintf("%s: the \"mask\" attribute of field %s: %s", fld_errs, fname, issue);
            }
            return "date";
        }
        return "time";
    }

    #! validate field type
    private checkType(string fld_errs, string key, string value) {
        # a type that is not valid in its encoding is not looked up, which would raise for a UTF-16 string
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(value) || !Types{value})
            throw "CSV-TYPE-ERROR", sprintf("%s: unknown field type %s for field %s (supported types: %y)", fld_errs,
                DataProvider::AbstractDataProvider::getErrorValue(value),
                DataProvider::AbstractDataProvider::getErrorName(key), Types.keys());
    }

    # get spec from options.fields for old Csv. Check spec param for new Csv
    private hash getSpec(*hash fields, string fld_errs, int C_OPTx) {
        hash spec = hash();
        if (fields) {
            if (fields.typeCode() != NT_HASH)
                throw errname, sprintf("%s: expecting a hash value; got %s (type %s) instead", fld_errs,
                    DataProvider::AbstractDataProvider::getErrorValue(fields), fields.type());

            hash checkIdx = hash();
            # iterate hash to process field descriptions
            foreach hash hi in (fields.pairIterator()) {
                hash h;
                # the field name as an error writes it: a name that is not valid in its encoding is described
                # (qore#9006)
                string fname = DataProvider::AbstractDataProvider::getErrorName(hi.key);
                h.idx = $#;
                h.header = hi.key;
                switch (hi.value.typeCode()) {
                    case NT_STRING: {
                        checkType(fld_errs, hi.key, hi.value);
                        h.type = hi.value;
                        break;
                    }
                    case NT_HASH: {
                        if (hi.value.empty())
                            throw errname, sprintf("%s: empty hash passed as description for field %s", fld_errs, fname);
                        foreach hash fh in (hi.value.pairIterator()) {
                            bool found = True;
                            switch (fh.key) {
                                case "type": {
                                    checkType(fld_errs, hi.key, fh.value);
                                    h.type = fh.value;
                                    break;
                                }
                                case "header":
                                case "format":
                                case "mask": {
                                    if (fh.value.typeCode() != NT_STRING)
                                        throw errname, sprintf("%s: field %s \"%s\" attributes expects a string value; got %y instead", fld_errs, fname, fh.key, fh.value.type());
                                    h{fh.key} = fh.value;
                                    break;
                                }
                                case "timezone": {
                                    # TZINFO-ERROR escapes the invalid bytes of a string that is not valid in its
                                    # encoding, and a sandbox denial keeps its own error (qore#9006)
                                    h.timezone = new TimeZone(fh.value);
                                    break;
                                }
                                case "quote": {
                                    # how the field is quoted when it is written (see csvwriter_quoting)
                                    if (!(self instanceof AbstractCsvWriter)) {
                                        found = False;
                                        break;
                                    }
                                    h.quote = parse_boolean(fh.value);
                                    break;
                                }
                                case "code": {
                                    if (!fh.value.callp())
                                        throw errname, sprintf("%s: field %s \"%s\" attributes expects a callable value to process the field value; got %y instead", fld_errs, fname, fh.key, fh.value.type());
                                    h.code = fh.value;
                                    break;
                                }
                                default: {
                                    found = False;
                                }
                            }
                            if (!found && C_OPTx == C_OPT2) {
                                found = True;
                                switch (fh.key) {
                                    case "value":
                                    case "default":
                                        h{fh.key} = fh.value;
                                        break;
                                    case "index":
                                        # a string that is not valid in its encoding is not converted, which raises for
                                        # UTF-16 (qore#9006)
                                        if (DataProvider::AbstractDataProvider::isEncodingInvalid(fh.value)) {
                                            throw errname, sprintf("%s: field %s \"%s\" does not contain an integer "
                                                "value; got %s", fld_errs, fname, fh.key,
                                                DataProvider::AbstractDataProvider::getErrorValue(fh.value));
                                        }
                                        if (int(fh.value) != fh.value)
                                            throw errname, sprintf("%s: field %s \"%s\" does not contain an integer value; %n vs. %s", fld_errs, fname, fh.key, int(fh.value),
                                                DataProvider::AbstractDataProvider::getErrorValue(fh.value));
                                        h.idx = int(fh.value);
                                        if (h.idx < 0 || h.idx >= fields.size()) {
                                            throw errname, sprintf("%s: field %s \"%s\" has value %d out off range 0..%d", fld_errs, fname, fh.key, h.idx, fields.size()-1);
                                        }
                                        break;
                                    case "regex":
                                        if (fh.value.typeCode() != NT_STRING) {
                                            throw errname, sprintf("%s: field %s \"%s\" attributes expects a string value; got %y instead", fld_errs, fname, fh.key, fh.value.type());
                                        }
                                        h{fh.key} = fh.value;
                                        break;
                                    default:
                                        found = False;
                                }
                            }
                            if (!found) {
                                throw errname, sprintf("%s: unknown field attribute value %s given for field %s "
                                    "(supported attribute values: %y)", fld_errs,
                                    DataProvider::AbstractDataProvider::getErrorName(fh.key),
                                    fname, FieldAttrs);

                            }
                        }
                        if (!h.type)
                            h.type = "*string";
                        # the type without the optional "*" prefix
                        string base_type = h.type[0] == "*" ? h.type.substr(1) : h.type;
                        if (h.timezone && base_type != "date") {
                            throw errname, sprintf("%s: field %s is type %y, but the \"timezone\" attribute was also "
                                "given, which is only valid for \"date\" fields", fld_errs, fname, h.type);
                        }
                        # "mask" is a ValueMask mask for dates and numbers
                        if (exists h.mask) {
                            h.mask_kind = checkMask(h, fld_errs, hi.key, base_type);
                        }
                        # "format" is a date mask for dates and a number format for numbers
                        if (exists h.format) {
                            if (NumberFormatTypes{base_type}) {
                                checkNumberFormat(h.format, sprintf("%s: the \"format\" attribute of field %s",
                                    fld_errs, fname));
                            } else if (base_type != "date") {
                                throw errname, sprintf("%s: field %s is type %y, but the \"format\" attribute was "
                                    "also given, which is only valid for \"date\", \"int\", \"float\", and "
                                    "\"number\" fields", fld_errs, fname, h.type);
                            }
                        }
                        break;
                    }
                    default: {
                        throw errname, sprintf("%s: invalid value passed as the field description for field %s; expecting \"string\" or \"hash\"; got %y instead", fld_errs, fname, hi.value.type());
                    }
                }
                if (exists checkIdx{h.idx}) {
                    throw errname, sprintf("%s: field %s \"index\" causes index violation %d", fld_errs, fname, h.idx);
                }
                if (tolwr) {
                    # a header that is not valid in its encoding cannot be converted (qore#9006)
                    if (DataProvider::AbstractDataProvider::isEncodingInvalid(h.header)) {
                        throw errname, sprintf("%s: the header of field %s is not valid in its encoding and cannot "
                            "be converted to lower case for the \"tolwr\" option", fld_errs, fname);
                    }
                    h.header = h.header.lwr();
                }

                checkIdx{h.idx} = True;
                spec.(hi.key) = h;
            }
        }
        return spec;
    }

    private hash getSpec1(*hash fields) {
        return (CSV_TYPE_SINGLE: getSpec(fields, "while processing the hash value for option key \"fields\"", C_OPT1));
    }

    private hash getSpec2(hash spec) {
        spec = spec ?? (CSV_TYPE_SINGLE: hash());
        foreach string i in (spec.keyIterator()) {
            # a key that is not valid in its encoding is described (qore#9006)
            spec{i} = getSpec(spec{i}, sprintf("while processing the hash value for spec key %s",
                DataProvider::AbstractDataProvider::getErrorName(i)), C_OPT2);
        }
        return spec;
    }

    /** Process headers and add missing field specification, consider reordering fields in specification

        @return a list of field names in order of csv record
    */
    private list<string> adjustFieldsFromHeaders(string type, *list<auto> headers, bool check = False) {
        # a header name is the name of a field and its key in each record; a name with a NUL character cannot be a
        # hash key, so the data cannot be read to records
        foreach auto header in (headers) {
            if (header.typeCode() == NT_STRING && header.contains(chr(0))) {
                throw errname, sprintf("CSV header name \"%s\" contains a NUL character, which a Qore hash key cannot "
                    "hold", Qore::replace(header, chr(0), "\\x00"));
            }
        }
        hash<auto> spec = m_specs{type} ?? {};
        # issue #2179: ensure that all field specifications match headers set
        if (check && spec && headers) {
            #printf("type: %y spec: %y headers: %y\n", type, spec, headers);
            # get spec with actual header names
            hash spec_copy = spec;
            foreach hash h in (spec_copy.pairIterator()) {
                if (h.value.header)
                    spec_copy{h.value.header} = remove spec_copy{h.key};
            }
            *hash h1 = spec_copy - headers;
            if (h1) {
                # the headers can be read from the data, which may not be valid in its encoding (qore#9006)
                throw errname, sprintf("field specification for record %s refers to the following fields not "
                    "reflected in the header: %s; known fields: %s",
                    DataProvider::AbstractDataProvider::getErrorName(type),
                    DataProvider::AbstractDataProvider::getErrorNames(keys h1),
                    DataProvider::AbstractDataProvider::getErrorValue(headers));
            }
        }
        list<string> csv_order = ();
        if (headers && tolwr)
            headers = (map $1.lwr(), headers);

        # look for header name if specified
        hash<auto> fld_by_hdr = {};
        hash<string, int> hdr_idxs = map {$1: $#}, headers;

        m_specs{type} = {};

        foreach string f in (keys spec) {
            fld_by_hdr{spec{f}.header} = f;
            if (!headerReorder) {
                # keep existing spec
                if (exists hdr_idxs{spec{f}.header}) {
                    spec{f}.idx = hdr_idxs{spec{f}.header};
                    m_specs{type}{f} = spec{f};
                    push csv_order, f;
                    remove hdr_idxs{spec{f}.header};
                }
            }
        }

        # change field specificiation to follow header order
        foreach string h in (headers) {
            if (!exists hdr_idxs{h}) {
                # header already in spec
                continue;
            }
            string f = fld_by_hdr{h} ?? h;
            m_specs{type}{f} = spec{f} ?? ("type": "*string", "header": h);
            m_specs{type}{f}.idx = hdr_idxs{h};
            push csv_order, f;
            remove hdr_idxs{h};
        }

        return csv_order;
    }
} # class CsvHelper
