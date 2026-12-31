# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore FixedLengthWriteDataProvider class definition

/*  FixedLengthWriteDataProvider.qc Copyright 2012 - 2024 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FixedLengthUtil module
public namespace FixedLengthUtil {
#! Writes the lines to the output of the data provider, from any thread
class FixedLengthProviderWriter inherits FixedLengthAbstractWriter {
    private:internal {
        ProviderOutputStream output;
        string encoding;
    }

    constructor(ProviderOutputStream output, hash<auto> specs, *hash<auto> opts)
            : FixedLengthAbstractWriter(specs, opts) {
        self.output = output;
        encoding = opts.encoding ?? get_default_encoding();
    }

    write(hash<auto> line) {
        output.write(convert_encoding(formatLine(line) + m_opts.eol, encoding).toBinary());
    }

    write(list<auto> lines) {
        map write($1), lines;
    }

    write(Qore::AbstractIterator lines) {
        map write($1), lines;
    }
}

#! Provides a data provider for writing fixed-length files
/** File options are checked at construction. The first record or finishCreate() opens the destination
    and reports any open error. Discarding an unused provider leaves existing contents intact.

    Without a path and a stream, the text stays in memory until the provider ends, and nothing returns it.
*/
public class FixedLengthWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "FixedLengthWriteDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "Output path",
                "short_desc": "Where to write the output file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The path to the fixed-length data; mutually exclusive with \"stream\"; the output location "
                    "is handled by a call to [FileLocationHandler::getOutputStreamForLocation()]("
                    "https://qoretechnologies.com/manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html#a9d1ca411ea23126280b9d2e4b4b3ede9",
                "exclusive_with": ("stream",),
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Output stream",
                "short_desc": "An output stream object for the fixed-length data",
                "type": AbstractDataProviderType::get(new Type("OutputStream")),
                "desc": "an output stream for fixed-length data; mutually exclusive with \"path\"",
                "exclusive_with": ("path",),
            },
            "spec": <DataProviderOptionInfo>{
                "display_name": "Record descriptions",
                "short_desc": "The fixed-length record specification hash",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "The fixed-length record specification hash",
                "required": True,
            },
            "date_format": <DataProviderOptionInfo>{
                "display_name": "Date format",
                "short_desc": "The default mask for date value output formatting",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The default mask for `date` value output formatting; see "
                    "[Date Formatting Codes](https://qoretechnologies.com/manual/qorus/current/qore/lang/html/"
                    "group__date__and__time__functions.html#date_formatting) for more information",
                "example_value": "YYYY-MM-DD HH:mm:SS.xx",
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Character encoding",
                "short_desc": "The output character encoding",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The output character encoding for the data",
                "default_value": "UTF-8",
            },
            "eol": <DataProviderOptionInfo>{
                "display_name": "End of line chars",
                "short_desc": "The end of line / record character(s)",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The end of line / record character(s); if not present, the current platform standard will be "
                    "used",
            },
            "file_flags": <DataProviderOptionInfo>{
                "display_name": "File flags",
                "short_desc": "Additional writer file open flags",
                "type": AbstractDataProviderType::get(SoftIntType),
                "desc": "Additional writer file open flags; `O_WRONLY | O_CREAT` is used by default; use `O_EXCL` to "
                    "ensure not to overwrite the target or `O_TRUNC` to replace any existing file or `O_APPEND` to "
                    "append to an existing file",
            },
            "number_format": <DataProviderOptionInfo>{
                "display_name": "Output number format",
                "short_desc": "The default output format for 'int', 'float', and 'number' fields",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The default output format for `int`, `float`, and `number` fields; it is a number format "
                    "string with 1 to 3 fields as follows: "
                    "*<thousands_separator>*[*<decimal_separator>*[*<decimals>*]]; ex: `\".,3\"` (= `.` for the "
                    "thousands separator, `,` for the decimal separator, and 3 digits after the decimal place)",
                "example_value": ".,3",
            },
            "truncate": <DataProviderOptionInfo>{
                "display_name": "Truncate long fields",
                "short_desc": "Truncate field values automatically",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "Controls whether to truncate an output field value if it's bigger than its specified "
                    "`length`; the default is `false`",
                "default_value": False,
            },
            "tab2space": <DataProviderOptionInfo>{
                "display_name": "Convert tabs to spaces",
                "short_desc": "Convert tabs to spaces automatically",
                "type": AbstractDataProviderType::get(SoftIntType),
                "desc": "Controls whether to replace tabs with spaces, and its value determines how many spaces to "
                    "output in place of one tab character",
                "example_value": 4,
            },
        };

        #! write option list
        const list<string> FixedLengthWriteOptionList = keys (ConstructorOptions - ("path", "stream", "spec"));
    }

    private {
        #! the writer object
        FixedLengthAbstractWriter writer;
    }

    private:internal {
        #! The output, if a path was given
        *ProviderOutputStream output;

        #! The writer of the output; if a derived class has replaced the inherited one, an unused output is not opened
        *FixedLengthAbstractWriter output_writer;

        #! The path given as an argument, not with the \c path option
        *string file_name;

        #! The writer of the text in memory, without a path and a stream
        *FixedLengthAbstractWriter memory_writer;
    }

    #! Creates the FixedLengthWriteDataProvider with the output path and optionally an option hash
    /** @param path The output file to write
        @param specs Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts Global options; see @ref fixedlengthglobals for valid values

        @throw FIXED-LENGTH-UTIL-PADDING-ERROR record padding error
    */
    constructor(string path, hash<auto> specs, *hash<auto> opts) {
        # the path is the creator's input (qore#7806)
        check_creator_file_access("the path of a fixed-length write data provider");
        file_name = path;
        output = new ProviderOutputStream(path, O_WRONLY | O_CREAT | (opts.file_flags ?? 0), NOTHING);
        writer = output_writer = new FixedLengthProviderWriter(output, specs, opts);
        output.start();
    }

    #! Creates the FixedLengthWriteDataProvider with the output data stream where data will be writeen and an option hash
    /** @param stream the output stream for writing the data
        @param specs Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts Global options; see @ref fixedlengthglobals for valid values

        @throw FIXED-LENGTH-UTIL-PADDING-ERROR record padding error
    */
    constructor(OutputStream stream, hash<auto> specs, *hash<auto> opts) {
        writer = new FixedLengthWriter(stream, specs, opts);
    }

    #! Returns the object name
    string getName() {
        return file_name ?? sprintf("stream %s", self.uniqueHash());
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("CONSTRUCTOR-ERROR", "cannot provide both \"stream\" and \"path\" options; use either one or the other");
            }
            output = new ProviderOutputStream(copts.path);
            writer = output_writer = new FixedLengthProviderWriter(output, copts.spec,
                copts{FixedLengthWriteOptionList});
            output.start();
            return;
        }
        if (copts.stream) {
            writer = new FixedLengthWriter(copts.stream, copts.spec, copts{FixedLengthWriteOptionList});
            return;
        }
        # create a dummy stream output object
        writer = memory_writer = new FixedLengthWriter(new StringOutputStream(), copts.spec,
            copts{FixedLengthWriteOptionList});
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return writer.getRecordType();
    }

    #! Creates the given record to the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (memory_writer && keep_limited && writer == memory_writer) {
            # the text stays in memory until the provider ends
            keepValue("fixed-length-write", rec);
            on_error cancelKeptRecord();
            writer.write(rec);
            acceptKeptRecord();
        } else {
            writer.write(rec);
        }
        return rec;
    }

    #! Creates the output even if the result has no records
    private auto finishCreateImpl() {
        if (output && (writer == output_writer || output.isOpened())) {
            # more records can follow, except after a location that is not a local file
            output.finish(True);
        }
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # FixedLengthUtil namespace
