# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapQuery.qc defines how the lists of Keap are asked for

/*  KeapQuery.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! A search option that Keap gets as a filter
/** @since KeapDataProvider 1.7
*/
public hashdecl KeapFilterInfo {
    #! The name of the filter in the documentation of the API
    string name;

    #! The fields of a record that one of has to have the value; empty if the record does not tell it
    /** An entry is the name of a field, or the name of a field and the one of a field in it, separated by a dot
    */
    list<string> fields = ();

    #! @ref True if an asterisk at the end of the value stands for any text
    bool wildcard = False;
}

#! A list of Keap
/** @since KeapDataProvider 1.7
*/
public hashdecl KeapListInfo {
    #! The path of the list, which is also the name of the list in the answer and the kind of its records
    string name;

    #! The search option with the ID of a single record
    *string id_option;

    #! The search options that are filters
    hash<string, hash<KeapFilterInfo>> filters = {};

    #! Earlier names of the fields that the list can be ordered by, and the documented ones
    hash<string, string> orders = {};

    #! The field that the list is ordered by if only the direction is given
    *string default_order;

    #! The fields that are requested, because Keap leaves out some of them otherwise
    list<string> fields = ();

    #! The fields that are requested for a single record
    list<string> record_fields = ();
}

#! Writes the parameters of a list as version 2 of the Keap API documents them
/** @since KeapDataProvider 1.7
*/
public class KeapQuery {
    public {
        #! The directions of the order
        const Directions = {
            "ASCENDING": "asc",
            "DESCENDING": "desc",
        };
    }

    #! Returns the text of the \c filter parameter for the search options
    /** @param filters the search options that are filters
        @param options the search options

        @return the filters, separated by semicolons, or @ref nothing if all filter values
        are missing or empty strings

        @throw SEARCH-OPTION-ERROR a value starts with <tt>=</tt> or contains <tt>;</tt>, <tt>==</tt>,
        <tt>!=</tt>, <tt>&lt;</tt> or <tt>&gt;</tt>
    */
    static *string getFilter(hash<string, hash<KeapFilterInfo>> filters, *hash<auto> options) {
        list<string> rv = ();
        foreach string option in (KeapQuery::getUsedFilters(filters, options)) {
            string value = KeapQuery::getText(options{option});
            if (value =~ /;|==|!=|[<>]|^=/) {
                throw "SEARCH-OPTION-ERROR", sprintf("Keap cannot search for the value %y of the search option %y: a "
                    "semicolon ends a filter, and \"==\", \"!=\", \"<\", and \">\" are operators", value, option);
            }
            push rv, filters{option}.name + "==" + value;
        }
        return rv ? rv.join(";") : NOTHING;
    }

    #! Returns @ref True if the record has the values of the search options
    /** Upper and lower case, accents, and spaces around the value make no difference.  A filter counts only if one of
        its fields is in the record

        @param record the record as Keap gives it
        @param filters the search options that are filters
        @param options the search options
    */
    static bool matches(hash<auto> record, hash<string, hash<KeapFilterInfo>> filters, *hash<auto> options) {
        foreach string option in (KeapQuery::getUsedFilters(filters, options)) {
            hash<KeapFilterInfo> info = filters{option};
            list<string> found = ();
            bool known = False;
            foreach string field in (info.fields) {
                list<string> names = field.split(".");
                if (record.hasKey(names[0])) {
                    known = True;
                    found += KeapQuery::getValues(record{names[0]}, names[1]);
                }
            }
            if (!known) {
                continue;
            }
            string value = KeapQuery::getComparable(options{option});
            if (info.wildcard && value =~ /\*$/) {
                splice value, -1;
                if (!(map $1, found, $1.equalPartial(value))) {
                    return False;
                }
            } else if (!inlist(value, found)) {
                return False;
            }
        }
        return True;
    }

    #! Returns the text of the \c order_by parameter
    /** @param list_info the list
        @param order_by the field, which can have the direction after a space; an earlier name is replaced, any other
        one goes to Keap as it is
        @param direction the direction if \a order_by does not have one

        @return the field and the direction, or @ref nothing if neither of them is given
    */
    static *string getOrder(hash<KeapListInfo> list_info, *string order_by, *string direction) {
        list<string> words = (order_by ?? "") =~ x/(\S+)/g ?? ();
        *string field = words[0] ? (list_info.orders{words[0]} ?? words[0]) : NOTHING;
        *string dir = words[1] ?? Directions{direction ?? ""} ?? direction;
        if (!field && !dir.val()) {
            return NOTHING;
        }
        return (field ?? list_info.default_order) + " " + (dir.val() ? dir : "asc");
    }

    #! Returns the search options that are filters and have a value
    private static list<string> getUsedFilters(hash<string, hash<KeapFilterInfo>> filters, *hash<auto> options) {
        return (map $1, keys filters, exists options{$1} && options{$1} !== "") ?? ();
    }

    #! Returns the texts of a field, or of a field in it, for a comparison
    private static list<string> getValues(auto value, *string name) {
        list<auto> values = value.typeCode() == NT_LIST ? value : (value,);
        if (name) {
            values = map $1{name}, values, $1.typeCode() == NT_HASH;
        }
        return (map KeapQuery::getComparable($1), values, exists $1) ?? ();
    }

    #! Returns the text of a value for a comparison
    private static string getComparable(auto value) {
        return trim(KeapQuery::getText(value)).unaccent().lwr();
    }

    #! Returns the text of a value
    private static string getText(auto value) {
        return value.typeCode() == NT_BOOLEAN ? (value ? "true" : "false") : string(value);
    }
}

} # namespace KeapDataProvider
