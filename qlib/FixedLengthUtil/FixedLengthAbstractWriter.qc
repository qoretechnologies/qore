# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FixedLengthAbstractWriter.qc Qore user module for working with files with fixed lines length

/*  FixedLengthAbstractWriter Copyright 2015 - 2026 Qore Technologies, s.r.o.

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

#! The FixedLengthUtil namespace contains all the definitions in the FixedLengthUtil module
public namespace FixedLengthUtil {
#! Structured abstract writer for fixed-length lines
public class FixedLengthAbstractWriter inherits FixedLengthBase {
    private {
        string m_state;
        int m_linescount = 0;
    }

    #! creates the FixedLengthAbstractWriter object
    /**
        @param specs Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts Global options; see @ref fixedlengthglobals for valid values
    */
    constructor(hash<auto> specs, *hash<auto> opts)
        : FixedLengthBase(specs, FixedLengthAbstractWriter::checkOptions(opts)) {
        # validate padding options
        HashIterator hit(specs);
        while (hit.next()) {
            HashIterator cit(hit.getValue());
            while (cit.next()) {
                if (cit.getValue(){"padding"}) {
                    if (cit.getValue(){"padding"} != "left" && cit.getValue(){"padding"} != "right")
                        throw "FIXED-LENGTH-UTIL-PADDING-ERROR", sprintf("record type: %s; field: %s; Key: padding; value must be 'left' or 'right'. Got: %s",
                                                                         hit.getKey(), cit.getKey(), cit.getValue(){"padding"});
                }
                if (cit.getValue(){"padding_char"} && cit.getValue(){"padding_char"}.length() != 1) {
                    throw "FIXED-LENGTH-UTIL-PADDING-ERROR", sprintf("record type: %s; field: %s; Key: padding; value must have a character length of 1; got: %d instead",
                                                                     hit.getKey(), cit.getKey(), cit.getValue(){"padding_char"}.length());
                }
            }
        }
    }

    private static *hash<auto> checkOptions(*hash<auto> opts) {
        string errname = 'RECORD-WRITER-ERROR';
        hash<auto> new_opts += opts;
        if (exists new_opts.eol) {
            if (new_opts.eol.typeCode() != NT_STRING)
                throw errname, sprintf("expecting a string value to option \"eol\"; got %s (type %s) instead",
                    DataProvider::AbstractDataProvider::getErrorValue(new_opts.eol), new_opts.eol.type());
            if (DataProvider::AbstractDataProvider::isEncodingInvalid(new_opts.eol) || !EOLS{new_opts.eol})
                throw errname, sprintf("expecting a known end of line value to option \"eol\"; got %s instead",
                    DataProvider::AbstractDataProvider::getErrorValue(new_opts.eol));
        } else {
            new_opts.eol = "\n";
        }

        if (exists new_opts.tab2space && (new_opts.tab2space.typeCode() != NT_INT || new_opts.tab2space < 0))
            throw errname, sprintf("expecting a non-negative int value to option \"tab2space\"; got %s (type %s) instead",
                DataProvider::AbstractDataProvider::getErrorValue(new_opts.tab2space), new_opts.tab2space.type());

        return new_opts;
    }

    #! get processed lines count
    int linesCount() {
        return m_linescount;
    }

    #! Formats a single line from a hash describing the record type and its contents
    /**
        @param line a hash describing the record to be formatted; the hash must have the following keys:
        - \c "type": a string giving the record type (must be defined in @ref fixedlengthspec given in the constructor)
        - \c "record": a hash or a typed hash (@ref hashdecl "hashdecl") giving the input record to be rendered (with keys as defined in the @ref fixedlengthspecrecordhash for the record identified by the \a type argument)

        @throw INVALID-LINE-DATA line argument missing either \a type or \a record keys
        @throw INVALID-RECORD record name (\a type key in the record hash) not recognized
        @return the line in the output encoding (the \c "encoding" option, or the default encoding), each field the
        length of its specification in bytes of that encoding

        @throw FIELD-INPUT-ERROR the input value is too large to render into the output field, or a string value of an
        \c "int", \c "float" or \c "number" field is not a number of its type
        @throw FIXED-LENGTH-UTIL-CHARACTER-SPLIT the bytes of the field left after the value cannot be filled with whole
        padding characters in the output encoding (ex: an odd field length in UTF-16)
        @throw RECORD-TRANSITION-ERROR a record transition error occurred; an invalid record sequence was given in the input data
    */
    string formatLine(hash<auto> line) {
        # a typed hash (hashdecl) has only the keys that it declares, and reading another one raises an exception: such
        # a line or record is replaced with a hash without the hashdecl (qore#10245)
        if (line.fullType() != "hash<auto>") {
            hash<auto> h += line;
            line = h;
        }
        if (!line.type)
            throw "INVALID-LINE-DATA", sprintf("invalid line data; missing \"type\" key; got keys: %y", line.keys());
        if (!line.record)
            throw "INVALID-LINE-DATA", sprintf("invalid line data; missing \"record\" key; got keys: %y", line.keys());
        string type = line.type;
        if (!m_specs{type})
            throw "INVALID-RECORD", sprintf("unknown record type %y; valid records: %y", type, m_specs.keys());

        auto record = line.record;
        if (record.fullType() != "hash<auto>" && record.typeCode() == NT_HASH) {
            hash<auto> h += record;
            record = h;
        }

        # field lengths are bytes of the output encoding
        string enc = m_opts.encoding ?? get_default_encoding();
        string result = convert_encoding("", enc);
        foreach string field in (keys m_specs{type}) {
            # field description
            hash<auto> fh = m_specs{type}{field};

            auto value = record{field} ?? fh.default;  # default value from specification
            int tc = value.typeCode();
            # dates, lists, hashes, objects and other values that are no numbers
            if ((tc >= NT_BINARY || tc == NT_DATE) && tc != NT_NUMBER
                && (fh.type == "int" || fh.type == "float" || fh.type == "number")) {
                throw "FIELD-INPUT-ERROR", sprintf("invalid %s value %y for field %y", fh.type, value, field);
            }
            # format output
            switch (fh.type) {
                case "int": {
                    switch (value.typeCode()) {
                        case NT_STRING:
                            # a string is written as given, so it must be an integer in the field's number format
                            checkNumericInput(field, fh.type, value, fh.format ?? m_opts.number_format);
                            break;
                        case NT_FLOAT:
                        case NT_NUMBER:
                            if (value != int(value)) {
                                throw "FIELD-INPUT-ERROR", sprintf("invalid int value %y for field %y: not an integer",
                                    value, field);
                            }
                            # written without decimals, so that it is read back in any number format
                            value = string(int(value));
                            break;
                        default:
                            value = string(value);
                            break;
                    }
                    break;
                }
                case "float":
                case "number": {
                    *string fmt = fh.format ?? m_opts.number_format;
                    # a string is either written as given or converted to a number to format it, so it must be a
                    # plain number
                    if (value.typeCode() == NT_STRING) {
                        checkNumericInput(field, fh.type, value);
                    }
                    if (fmt)
                        value = formatNumericValue(field, value, fmt);
                    else if (value.typeCode() != NT_STRING)
                        value = getValueText(field, value, fh.length, enc);
                    break;
                }
                case "date": {
                    switch (value.typeCode()) {
                        case NT_DATE: {
                            *string fmt = fh.format ?? m_opts.date_format;
                            value = fmt ? value.format(fmt) : string(value);
                            break;
                        }
                        case NT_STRING:
                            break;
                        default:
                            value = getValueText(field, value, fh.length, enc);
                            break;
                    }
                    break;
                }
                default:
                    if (value.typeCode() != NT_STRING)
                        value = getValueText(field, value, fh.length, enc);
                    break;
            }

            # Convert tabs to spaces
            if (exists fh.tab2space || exists m_opts.tab2space) {
                value = replace (value, "\t", strmul(' ', fh.tab2space ?? m_opts.tab2space));
            }

            if (value.encoding() != enc) {
                value = convert_encoding(value, enc);
            }
            int len = value.size();
            # Validate and truncate if configured to do so
            if (len > fh.length) {
                if (!(fh.truncate ?? m_opts.truncate))
                    throw "FIELD-INPUT-ERROR", sprintf("Value %y (%d bytes in %s) too large to pack into field: %s (%d "
                        "bytes)", value, len, enc, field, fh.length);
                # the whole characters that fit the field
                binary bytes = binary(value);
                int cut = fh.length;
                while (cut > 0 && FixedLengthAbstractIterator::splitsCharacter(bytes, cut, enc)) {
                    --cut;
                }
                value = binary_to_string(bytes.substr(0, cut), enc);
                len = cut;
            }

            # do output justification
            int spacingsize = fh.length - len;
            if (spacingsize) {
                string padding_char = convert_encoding(fh.padding_char ?? " ", enc);
                if (spacingsize % padding_char.size()) {
                    throw "FIXED-LENGTH-UTIL-CHARACTER-SPLIT", sprintf("field %y: the %d bytes of the field left after "
                        "value %y cannot be filled with whole padding characters %y of %d bytes in %s; field lengths are "
                        "in bytes", field, spacingsize, value, padding_char, padding_char.size(), enc);
                }
                string spacing = strmul(padding_char, spacingsize / padding_char.size());

                if (fh.padding == "left")
                    result += spacing + value;
                else if (!fh.padding && inlist (fh.type, ("int", "float", "number")))
                    if (fh.padding_char == '0' && inlist (value[0], ("-", "+")))
                        result += splice(value, 1, 0, spacing);
                    else
                        result += spacing + value;
                else
                    result += value + spacing;
            } else
                result += value;
        }

        if (!checkTransition(m_state, type)) {
            throw "RECORD-TRANSITION-ERROR", sprintf("record %y cannot follow record %y for line %y", (type ?? "<START>"), (m_state ?? "<START>"), result);
        }
        m_state = type;
        ++m_linescount;

        return result;
    }

    #! Throws \c FIELD-INPUT-ERROR if the string value of a numeric field is not a number of the field's type
    /** @param field the name of the field
        @param type the field type: \c "int", \c "float" or \c "number"
        @param value the string value of the field
        @param fmt the number format the value is in, if any

        @throw FIELD-INPUT-ERROR the value is not a number of the field's type

        @since FixedLengthUtil 1.7
    */
    private static checkNumericInput(string field, string type, string value, *string fmt) {
        if (!isNumericValue(type, value, fmt)) {
            throw "FIELD-INPUT-ERROR", sprintf("invalid %s value %y for field %y%s", type, value, field,
                fmt ? sprintf(" with number format %y", fmt) : "");
        }
    }

    #! Returns the text of a value that is not a string
    /** The default text of a number can have fewer digits than its value (qore#10419)

        @param field the name of the field
        @param value the value
        @param length the size of the field in bytes
        @param enc the encoding of the output

        @throw FIELD-INPUT-ERROR the value is an infinite or undefined number

        @since FixedLengthUtil 1.10
    */
    private static string getValueText(string field, auto value, int length, string enc) {
        string s = string(value);
        switch (value.typeCode()) {
            case NT_FLOAT:
                checkFinite(field, value.infp() || value.nanp());
                return float(s) == value && s.find("e") < 0 ? s : getFloatText(value, length, enc);
            case NT_NUMBER:
                checkFinite(field, value.infp() || value.nanp());
                if (number(s) == value) {
                    return s;
                }
                string text = DataProvider::getNumberText(value) ?? DataProvider::getExactNumberText(value);
                # Decimal inputs recreate their precision. A sum can instead have a short decimal
                # spelling at its own precision (1 + 1e-21), even if parsing it adds precision.
                if (text.size() >= s.size() + 10 && text =~ /0{10}|9{10}/) {
                    number parsed = number(text);
                    # A 128-bit operand can introduce a relative error of about 3e-39.
                    # Keep the longer text if it is within a few such errors of the result.
                    if (parsed.prec() > value.prec() && abs(number(s) - value) <= abs(value) * 1e-20n
                            && abs(parsed - value) > abs(value) * 1e-38n) {
                        return s;
                    }
                    # Repeated addition can reach the precision limit with a much longer exact
                    # spelling of the accumulated error. Only omit errors below the output precision.
                    if (parsed.prec() < value.prec() && abs(number(s) - value) <= abs(value) * 1e-36n) {
                        return s;
                    }
                }
                return text;
        }
        return s;
    }

    #! Returns the text of a floating-point value that needs more than 9 digits or has an exponent with them
    /** @param f the value
        @param length the size of the field in bytes
        @param enc the encoding of the output

        @return a text that is read back as the same value, with an exponent only if there is no room without it, or
        with more than 15 digits before the decimal point, or for values below 1e-15; if there is no room for it, the
        first 15 digits, as the others are often the error of a calculation (0.1 + 0.2 is 0.30000000000000004)

        @since FixedLengthUtil 1.10
    */
    private static string getFloatText(float f, int length, string enc) {
        list<string> texts = getFloatTexts(f);
        float rounded = float(sprintf("%.15g", f));
        if (rounded != f) {
            texts += getFloatTexts(rounded);
        }
        foreach string text in (texts) {
            if (convert_encoding(text, enc).size() <= length) {
                return text;
            }
        }
        return texts[0];
    }

    #! Returns the texts that are read back as the given floating-point value, the preferred one first
    private static list<string> getFloatTexts(float f) {
        string s = DataProvider::getFloatText(f);
        string plain = s;
        if (s.find("e") < 0) {
            plain =~ s/\.0\z//;
        } else if (abs(f) >= 1e-15 && abs(f) < 1e15) {
            plain = DataProvider::getNumberText(f);
        }
        return (plain =~ /[.e]/ ? plain : plain + ".0", plain, s);
    }

    #! Returns a value in a number format with all its digits; a missing value gives an empty string
    /** @param field the name of the field
        @param value the value; a string must be a plain number
        @param fmt the number format

        @throw FIELD-INPUT-ERROR the value is an infinite or undefined number

        @since FixedLengthUtil 1.10
    */
    private static string formatNumericValue(string field, auto value, string fmt) {
        switch (value.typeCode()) {
            # also for an SQL NULL, which gives the default of the field, if any
            case NT_NOTHING:
                return "";
            case NT_STRING:
                # an empty string is a missing value too
                return value =~ /^\s*$/ ? "" : number(value).format(fmt);
            case NT_INT:
                return value.format(fmt);
            case NT_FLOAT:
            case NT_NUMBER:
                checkFinite(field, value.infp() || value.nanp());
                return value.format(fmt);
        }
        return format_number(fmt, value);
    }

    #! Throws \c FIELD-INPUT-ERROR for an infinite or undefined number
    private static checkFinite(string field, bool err) {
        if (err) {
            throw "FIELD-INPUT-ERROR", sprintf("cannot write an infinite or undefined number to field %y", field);
        }
    }

    #! A verification function to be called for each line. This method can be overridden to achieve a begin-to-end validation of the whole input file.
    /**
        @param from Type of previous line being processed
        @param to Type of the current line being processed
    */
    bool checkTransition(*string from, *string to) {
        return True;
    }

    #! Renders a single line for a single input record hash to the output
    /** @param line A hash representing input data to be written to the output; the hash must have the following keys:
        - \c "type": a string giving the record type (must be defined in @ref fixedlengthspec given in the constructor)
        - \c "record": a hash giving the input record to be rendered (with keys as defined in the @ref fixedlengthspecrecordhash for the record identified by the \a
 type argument)

        @throw INVALID-RECORD record name (\a type key in the record hash) not recognized
        @throw FIELD-INPUT-ERROR the input value is too large to render into the output field, or a string value of an
        \c "int", \c "float" or \c "number" field is not a number of its type
        @throw RECORD-TRANSITION-ERROR a record transition error occurred; an invalid record sequence was given in the input data
    */
    abstract write(hash<auto> line);

    #! iterates the input records and writes rendered versions of all input records to the output
    /** @param lines A list of input records; each list value must be a hash with the following keys:
        - \c "type": a string giving the record type (must be defined in @ref fixedlengthspec given in the constructor)
        - \c "record": a hash giving the input record to be rendered (with keys as defined in the @ref fixedlengthspecrecordhash for the record identified by the \a type argument)

        @throw INVALID-RECORD record name (\a type key in the record hash) not recognized
        @throw FIELD-INPUT-ERROR the input value is too large to render into the output field, or a string value of an
        \c "int", \c "float" or \c "number" field is not a number of its type
        @throw RECORD-TRANSITION-ERROR a record transition error occurred; an invalid record sequence was given in the input data
    */
    abstract write(list<auto> lines);

    #! iterates the input records and writes rendered versions of all input records to the output
    /** @param lines An iterator to stream input records; each iterator value must be a hash with the following keys:
        - \c "type": a string giving the record type (must be defined in @ref fixedlengthspec given in the constructor)
        - \c "record": a hash giving the input record to be rendered (with keys as defined in the @ref fixedlengthspecrecordhash for the record identified by the \a type argument)

        @throw INVALID-RECORD record name (\a type key in the record hash) not recognized
        @throw FIELD-INPUT-ERROR the input value is too large to render into the output field, or a string value of an
        \c "int", \c "float" or \c "number" field is not a number of its type
        @throw RECORD-TRANSITION-ERROR a record transition error occurred; an invalid record sequence was given in the input data
    */
    abstract write(Qore::AbstractIterator lines);
}
}