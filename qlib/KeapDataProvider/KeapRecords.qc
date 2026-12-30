# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapRecords.qc defines how the records of Keap are read

/*  KeapRecords.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Reads the records of version 2 of the Keap API
/** The data types of this module have the names of version 1 of the API, which version 2 does not have any more.  They
    are filled here, so that they can still be used; the names of version 2 stay in the record.

    @since KeapDataProvider 1.7
*/
public class KeapRecords {
    public {
        #! The earlier names that have another name in version 2, by kind of record
        /** The name of a field in another one is given after a dot; of a list, the first entry is used
        */
        const Names = {
            "contacts": {
                "email": "email_addresses.email",
                "phone1": "phone_numbers.number",
                "opt_in_reason": "email_addresses.opt_in_reason",
                "company_id": "company.id",
                "lead_source_id": "leadsource_id",
                "date_created": "create_time",
                "last_updated": "update_time",
            },
            "companies": {
                "date_created": "create_time",
                "last_updated": "update_time",
            },
            "opportunities": {
                "date_created": "created_time",
                "last_updated": "last_updated_time",
                "next_action_date": "next_action_time",
            },
            "orders": {
                "order_date": "order_time",
                "creation_date": "creation_time",
                "modification_date": "modification_time",
                "currency_code": "total.currency_code",
            },
            "order_items": {
                "product_id": "product.id",
            },
            "order_contact": {
                "first_name": "given_name",
                "last_name": "family_name",
            },
            "shipping_information": {
                "first_name": "given_name",
                "last_name": "family_name",
                "phone": "phone_number",
                "line1": "address.line1",
                "line2": "address.line2",
                "locality": "address.locality",
                "region": "address.region",
                "country_code": "address.country_code",
                "zip_code": "address.zip_code",
            },
            "tags": {
                "date_created": "create_time",
                "last_updated": "update_time",
            },
            "notes": {
                "body": "text",
                "user_id": "created_by_user_id",
                "date_created": "create_time",
                "last_updated": "update_time",
            },
            "tasks": {
                "completion_date": "completion_time",
                "creation_date": "create_time",
                "modification_date": "modification_time",
                "user_id": "assigned_to_user_id",
            },
            "emails": {
                "sent_date": "sent_time",
                "opened_date": "opened_time",
                "clicked_date": "clicked_time",
            },
            "files": {
                "date_created": "created_time",
                "last_updated": "updated_time",
            },
            "products": {
                "product_name": "name",
                "product_desc": "description",
                "product_price": "price",
            },
        };

        #! The number of decimals of the currencies that do not have two (ISO 4217)
        const Decimals = {
            "BIF": 0, "CLP": 0, "DJF": 0, "GNF": 0, "ISK": 0, "JPY": 0, "KMF": 0, "KRW": 0, "PYG": 0, "RWF": 0,
            "UGX": 0, "UYI": 0, "VND": 0, "VUV": 0, "XAF": 0, "XOF": 0, "XPF": 0,
            "BHD": 3, "IQD": 3, "JOD": 3, "KWD": 3, "LYD": 3, "OMR": 3, "TND": 3,
            "CLF": 4, "UYW": 4,
        };
    }

    #! Returns the record with the earlier names
    /** @param kind the kind of the record: the name of its list
        @param record the record as Keap gives it
    */
    static hash<auto> read(string kind, hash<auto> record) {
        hash<auto!> rv = KeapRecords::fill(kind, record);
        switch (kind) {
            case "companies":
                rv = KeapRecords::replace(rv, "email_address", \KeapRecords::getEmail());
                rv = KeapRecords::replace(rv, "phone_number", \KeapRecords::getNumber());
                break;

            case "orders":
                rv = KeapRecords::replace(rv, "total", \KeapRecords::getAmount());
                rv = KeapRecords::replace(rv, "contact", hash<auto> sub (hash<auto> contact) {
                    return KeapRecords::fill("order_contact", contact);
                });
                rv = KeapRecords::replace(rv, "shipping_information", hash<auto> sub (hash<auto> address) {
                    return KeapRecords::fill("shipping_information", address);
                });
                if (rv.order_items.typeCode() == NT_LIST) {
                    rv.order_items = map KeapRecords::readOrderItem($1), rv.order_items;
                }
                break;

            case "products":
                rv = KeapRecords::replace(rv, "product_price", \KeapRecords::getAmount());
                if (!exists rv.status && exists record.active) {
                    rv.status = record.active ? 1 : 0;
                }
                break;

            case "tasks":
                if (!exists rv.contact && exists record.contact_id) {
                    rv.contact = {"id": record.contact_id};
                }
                break;
        }
        return rv;
    }

    #! Returns the item of an order with the earlier names
    private static hash<auto> readOrderItem(hash<auto> item) {
        hash<auto!> rv = KeapRecords::fill("order_items", item);
        rv = KeapRecords::replace(rv, "price_per_unit", \KeapRecords::getAmount());
        return KeapRecords::replace(rv, "cost_per_unit", \KeapRecords::getAmount());
    }

    #! Fills the earlier names that are not in the record
    private static hash<auto!> fill(string kind, hash<auto> record) {
        hash<auto!> rv = record;
        foreach hash<auto> name in (Names{kind}.pairIterator()) {
            if (!exists rv{name.key}) {
                list<string> path = name.value.split(".");
                auto value = record{path[0]};
                if (path[1]) {
                    if (value.typeCode() == NT_LIST) {
                        # the first place of a contact has a name such as "EMAIL1"
                        list<auto> first = select value, $1.typeCode() == NT_HASH && $1.field =~ /1$/;
                        value = first[0] ?? value[0];
                    }
                    value = value.typeCode() == NT_HASH ? value{path[1]} : NOTHING;
                }
                if (exists value) {
                    rv{name.key} = value;
                }
            }
        }
        return rv;
    }

    #! Replaces a field that version 2 gives as an object
    private static hash<auto!> replace(hash<auto!> record, string name, code get) {
        if (record{name}.typeCode() == NT_HASH) {
            record{name} = get(record{name});
        }
        return record;
    }

    #! Returns the address of an object with an email address
    private static *string getEmail(hash<auto> value) {
        return value.email;
    }

    #! Returns the number of an object with a phone number
    private static *string getNumber(hash<auto> value) {
        return value.number;
    }

    #! Returns an amount that Keap gives in the smallest unit of its currency
    private static *float getAmount(hash<auto> value) {
        if (exists value.amount) {
            return value.amount / pow(10.0, Decimals{value.currency_code ?? ""} ?? 2);
        }
    }
}

} # namespace KeapDataProvider
