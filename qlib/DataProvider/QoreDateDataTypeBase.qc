# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreDateDataTypeBase class definition

/** QoreDateDataTypeBase.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! describes a data type based on a date type with validation for string parsing and time zone support
/** @note %Qore "soft" types that do not accept @ref nothing also accept @ref null; to ensure that soft types
    inheriting this class do not accept @ref null, use the \c qore.no_null option in the constructor
*/
public class QoreDateDataTypeBase inherits QoreDataType {
    private {
        #! supported options
        const hash<string, hash<DataProviderTypeOptionInfo>> SupportedOptions = {
            "date.output_timezone": <DataProviderTypeOptionInfo>{
                "type": "object<TimeZone>",
                "desc": "the time zone to use when writing to the type; durations are not changed",
            },
        };

        #! supported soft options
        const hash<string, hash<DataProviderTypeOptionInfo>> SupportedSoftOptions = {
            "date.format": <DataProviderTypeOptionInfo>{
                "type": Type::String,
                "desc": "the format string for converting strings to dates",
            },
            "date.input_timezone": <DataProviderTypeOptionInfo>{
                "type": "object<TimeZone>",
                "desc": "the time zone for external data when writing to the type and converting strings to dates",
            },
        };
    }

    #! creates the object
    /** @throw TYPE-ERROR invalid type; must be a date type
    */
    private constructor(Type type, *hash<auto> options, *hash<auto> tags) : QoreDataType(type, options, tags) {
        if (type.getBaseTypeCode() != NT_DATE) {
            throw "TYPE-ERROR", sprintf("cannot create a %s object from type %y", self.className(),
                type.getName());
        }
        # set the input timezone option unconditionally
        if (!options."date.input_timezone") {
            self.options."date.input_timezone" = TimeZone::get();
        }
    }

    #! sets the given option without any validation of the option
    private setOptionIntern(string opt, auto value) {
        QoreDataType::setOptionIntern(opt, value);
        # dates are converted if there is an output time zone
        if (opt == "date.output_timezone") {
            setBaseTypeDirect(!value);
        }
    }

    #! Marks the time zones of the options and the Qore type that the type holds as shared; see
    #! AbstractDataProviderType::shareHeldValues()
    /** @since DataProvider 3.28
    */
    private shareHeldValues() {
        QoreDataType::shareHeldValues();
        # immutable values, which every caller of a registry of the type gets with it (qore#8992)
        foreach string opt in (("date.input_timezone", "date.output_timezone")) {
            if (options{opt} instanceof TimeZone) {
                SandboxManager::shareObject(options{opt}, False);
            }
        }
    }

    #! returns the value if the value can be assigned to the type
    /** @param value the value to assign to the type

        @return the value to be assigned; can be converted by the type

        @throw TYPE-VALUE-ERROR value cannot be assigned to type, or a soft date type cannot parse the text of the
        value as a date
    */
    auto acceptsValue(auto value) {
        if (exists value && value !== NULL) {
            # try to convert from the source type
            if (value.typeCode() !== NT_DATE) {
                # only convert if the type can be converted
                if (!soft_type || !accept_type_hash_simple{value.type()}) {
                    throw "TYPE-VALUE-ERROR", sprintf("type %y cannot be assigned from a value of type %y",
                        getName(), value.type());
                }
                try {
                    if (value.typeCode() == NT_FLOAT || value.typeCode() == NT_NUMBER) {
                        # TimeZone::date() takes whole seconds: the fraction is given as microseconds
                        int seconds = value.toInt();
                        value = options."date.input_timezone".date(seconds,
                            round((value - seconds) * 1000000).toInt());
                    } else {
                        value = options."date.input_timezone".date(value, options."date.format");
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # text that is not a date is a refused value, as non-numeric text is for the soft numeric types
                    if (ex.err != "INVALID-DATE") {
                        rethrow;
                    }
                    rethrow "TYPE-VALUE-ERROR", sprintf("value %y cannot be parsed by type %y: %s", value, getName(),
                        ex.desc), ex.arg;
                }
            }

            # convert to the output TimeZone if necessary; a duration has no time zone, and TimeZone::date() would make
            # an absolute date of it
            if (options."date.output_timezone" && value.absolute()) {
                value = options."date.output_timezone".date(value);
            }
            checkConstraints(value);
            return value;
        }
        return QoreDataType::acceptsValue(value);
    }

    #! returns supported options
    *hash<string, hash<DataProviderTypeOptionInfo>> getSupportedOptions() {
        return QoreDataType::getSupportedOptions() + SupportedOptions + (soft_type ? SupportedSoftOptions : NOTHING);
    }

    #! returns a "soft" type equivalent to the current type
    /** @return a "soft" type equivalent to the current type, with the same validation constraints
    */
    AbstractDataProviderType getSoftType() {
        if (soft_type) {
            return self;
        }
        return keepNullOption(new QoreDateDataTypeBase(or_nothing_type ? SoftDateOrNothingType : SoftDateType,
            getOptions())).copyWithConstraints(constraints);
    }
}
}
