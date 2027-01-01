# -*- mode: qore; indent-tabs-mode: nil -*-

/*  InvoicingAppRequests.qc Copyright 2026 Qore Technologies, s.r.o.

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

%requires FsUtil

# The cases of the InvoicingAppRequests-<application>.qtest tests: each runs the cases of one application, so that each
# takes a short time, and together they run every case

#! A local stand-in for the services that records the requests
class InvoicingServiceHandler inherits AbstractHttpRequestHandler {
    public {
        #! the requests received
        list<hash<auto>> requests = ();

        #! the answer to all requests instead of the one with the address of the request
        *hash<auto> answer;
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        if (TestConnectionCount::foreignTcpRequest(cx)) {
            return <HttpResponseInfo>{"code": 404};
        }
        # the address as it was sent; the server decodes the one in the headers
        string path = regex_subst(cx.raw_path, "^/", "");
        requests += {
            "method": hdr.method,
            "path": path,
            "organization": hdr."x-com-zoho-invoice-organizationid",
            "body": body ? parse_json(body.toString()) : NOTHING,
        };
        if (answer) {
            return <HttpResponseInfo>{
                "code": 200,
                "hdr": {"Content-Type": MimeTypeJson},
                "body": make_json(answer),
            };
        }
        # the ID is returned with the name of the record, as the services do
        hash<auto> rv = {"code": 0, "message": "done"};
        # each organization has records of its own: their IDs end with the organization's ID
        (string address, *string query) = path.split("?");
        *hash<auto> records = InvoicingAppRequestsBase::RecordLists{address.split("/").last()};
        if (hdr.method == "GET" && records) {
            string organization = (query =~ x/organization_id=([^&]*)/)[0] ?? "none";
            rv{records.name} = ({records.id: "460000-" + organization},);
        }
        if (hdr.method != "DELETE") {
            rv += map {$1: {"answer": path}}, InvoicingAppRequestsBase::RecordNames;
            rv.response.result = map {$1: {"answer": path}}, InvoicingAppRequestsBase::RecordNames;
        }
        return <HttpResponseInfo>{
            "code": 200,
            "hdr": {"Content-Type": MimeTypeJson},
            "body": make_json(rv),
        };
    }
}

/** Sends the requests of the actions of FreshBooks, Zoho Books, Zoho Inventory, and Zoho Invoice that address one
    record, and of those that create a record, to a local server: each action gets its option values as an application
    passes them (qore#10125)
*/
public class InvoicingAppRequestsBase inherits QUnit::Test {
    public {
        #! The keys that a record has in the answers
        const RecordNames = (
            "bill", "client", "contact", "contact_person", "estimate", "expense", "inventory_adjustment", "invoice",
            "item", "group_info", "item_group", "package", "payment", "project", "purchaseorder", "salesorder",
            "recurring_expense", "recurring_invoice", "service", "shipmentorder", "shipment_order",
        );

        #! The option that names the account, by application, with the value for the requests
        const AccountOptions = {
            "FreshBooks": {"account_id": "a2"},
            "ZohoBooks": {"organization_id": "o2"},
            "ZohoInventory": {"organization_id": "o2"},
            "ZohoInvoice": {"organization_id": "o2"},
        };

        #! What the form says at an option that is a part of the request, or a list of them
        const PartText = "Other fields of the API can be given here, too; they are sent without a check.";

        #! The options that the forms of these actions had in version 1.5, those that are required first
        /** Saved actions have values for them, so each one is still there, and no other one is required; the key
            \c types has the types of those that were no texts
        */
        const FormerInventoryOptions = {
            "create-contact": {
                "required": (
                    "contact_name",
                ),
                "optional": (
                    "company_name", "contact_type", "payment_terms", "currency_id", "website", "notes",
                ),
                "types": {"payment_terms": "int"},
            },
            "create-contact-person": {
                "required": (
                    "contact_id", "first_name",
                ),
                "optional": (
                    "last_name", "email", "phone", "designation",
                ),
            },
            "create-item-adjustment": {
                "required": (
                    "date", "reason", "adjustment_type", "line_items",
                ),
                "optional": (
                    "description", "reference_number",
                ),
                "types": {"line_items": "list"},
            },
            "create-item-group": {
                "required": (
                    "group_name", "unit",
                ),
                "optional": (
                    "description", "manufacturer", "brand", "items",
                ),
                "types": {"items": "list"},
            },
            "create-purchase-order": {
                "required": (
                    "vendor_id", "line_items",
                ),
                "optional": (
                    "purchaseorder_number", "date", "delivery_date", "reference_number", "notes",
                ),
                "types": {"line_items": "list"},
            },
            "create-sales-order": {
                "required": (
                    "customer_id", "line_items",
                ),
                "optional": (
                    "salesorder_number", "date", "shipment_date", "reference_number", "notes", "terms",
                ),
                "types": {"line_items": "list"},
            },
            "update-contact": {
                "required": (
                    "contact_id",
                ),
                "optional": (
                    "contact_name", "company_name", "contact_type", "payment_terms", "website", "notes",
                ),
                "types": {"payment_terms": "int"},
            },
            "update-invoice": {
                "required": (
                    "invoice_id",
                ),
                "optional": (
                    "customer_id", "line_items", "date", "due_date", "payment_terms", "discount", "notes", "terms",
                    "reference_number",
                ),
                "types": {"line_items": "list", "payment_terms": "int", "discount": "float"},
            },
            "update-item": {
                "required": (
                    "item_id",
                ),
                "optional": (
                    "name", "rate", "description", "sku", "unit", "purchase_rate",
                ),
                "types": {"rate": "float", "purchase_rate": "float"},
            },
            "update-item-group": {
                "required": (
                    "group_id",
                ),
                "optional": (
                    "group_name", "unit", "description", "manufacturer", "brand", "items",
                ),
                "types": {"items": "list"},
            },
            "update-purchase-order": {
                "required": (
                    "purchaseorder_id",
                ),
                "optional": (
                    "vendor_id", "line_items", "date", "delivery_date", "reference_number", "notes",
                ),
                "types": {"line_items": "list"},
            },
            "update-sales-order": {
                "required": (
                    "salesorder_id",
                ),
                "optional": (
                    "customer_id", "line_items", "date", "shipment_date", "reference_number", "notes", "terms",
                ),
                "types": {"line_items": "list"},
            },
        };

        #! The names of the records in the answers to these actions, and the name of the ID of each record
        const FormerInventoryAnswers = {
            "create-contact": ("contact", "contact_id"),
            "create-contact-person": ("contact_person", "contact_person_id"),
            "create-item-adjustment": ("inventory_adjustment", "inventory_adjustment_id"),
            "create-item-group": ("item_group", "group_id"),
            "create-purchase-order": ("purchaseorder", "purchaseorder_id"),
            "create-sales-order": ("salesorder", "salesorder_id"),
            "update-contact": ("contact", "contact_id"),
            "update-invoice": ("invoice", "invoice_id"),
            "update-item": ("item", "item_id"),
            "update-item-group": ("item_group", "group_id"),
            "update-purchase-order": ("purchaseorder", "purchaseorder_id"),
            "update-sales-order": ("salesorder", "salesorder_id"),
        };

        #! The fields that the request types of these actions take, and that their forms do not have
        const FormerInventoryRequestFields = {
            "create-contact": {"email": "ada@example.com", "phone": "+49 30 1234"},
            "create-purchase-order": {"expected_delivery_date": "2027-01-15"},
            "update-contact": {"email": "ada@example.com", "phone": "+49 30 1234"},
        };

        #! The dates among the former options of the updates: an empty one is sent, as before
        const EmptiedDates = {
            "update-invoice": ("date", "due_date"),
            "update-purchase-order": ("date", "delivery_date"),
            "update-sales-order": ("date", "shipment_date"),
        };

        #! The actions of Zoho Invoice that list records, with the address of the request
        const ListActions = {
            "list-contacts": "invoice/v3/contacts",
            "list-estimates": "invoice/v3/estimates",
            "list-expenses": "invoice/v3/expenses",
            "list-invoices": "invoice/v3/invoices",
            "list-items": "invoice/v3/items",
            "list-payments": "invoice/v3/customerpayments",
            "list-projects": "invoice/v3/projects",
            "list-recurring-expenses": "invoice/v3/recurringexpenses",
            "list-recurring-invoices": "invoice/v3/recurringinvoices",
        };

        #! The actions of Zoho Invoice that get one of the records in a list, by the action that lists them
        const GetActions = {
            "list-contacts": "get-contact",
            "list-estimates": "get-estimate",
            "list-expenses": "get-expense",
            "list-invoices": "get-invoice",
            "list-items": "get-item",
            "list-payments": "get-payment",
            "list-projects": "get-project",
            "list-recurring-expenses": "get-recurring-expense",
            "list-recurring-invoices": "get-recurring-invoice",
        };

        #! The lists of the services: the key of the list and that of the ID in a record, by the end of the address
        const RecordLists = {
            "bills": {"name": "bills", "id": "bill_id"},
            "contactpersons": {"name": "contact_persons", "id": "contact_person_id"},
            "contacts": {"name": "contacts", "id": "contact_id"},
            "currencies": {"name": "currencies", "id": "currency_id"},
            "customerpayments": {"name": "customerpayments", "id": "payment_id"},
            "estimates": {"name": "estimates", "id": "estimate_id"},
            "expenses": {"name": "expenses", "id": "expense_id"},
            "inventoryadjustments": {"name": "inventory_adjustments", "id": "inventory_adjustment_id"},
            "invoices": {"name": "invoices", "id": "invoice_id"},
            "itemgroups": {"name": "itemgroups", "id": "group_id"},
            "items": {"name": "items", "id": "item_id"},
            "packages": {"name": "packages", "id": "package_id"},
            "projects": {"name": "projects", "id": "project_id"},
            "purchaseorders": {"name": "purchaseorders", "id": "purchaseorder_id"},
            "recurringexpenses": {"name": "recurring_expenses", "id": "recurring_expense_id"},
            "recurringinvoices": {"name": "recurring_invoices", "id": "recurring_invoice_id"},
            "salesorders": {"name": "salesorders", "id": "salesorder_id"},
            "shipmentorders": {"name": "shipment_orders", "id": "shipment_id"},
            "taxes": {"name": "taxes", "id": "tax_id"},
        };

        #! An ID with special characters
        const SpecialId = "12/34?a=b&c";

        #! The actions: the options of each, and the request that it sends
        const Actions = {
            "FreshBooks": {
                "delete-client": ({"id": 7}, "PUT", "accounting/account/a2/users/clients/7",
                    {"client": {"vis_state": 1}}),
                "delete-estimate": ({"id": 7}, "PUT", "accounting/account/a2/estimates/estimates/7",
                    {"estimate": {"vis_state": 1}}),
                "delete-expense": ({"id": 7}, "PUT", "accounting/account/a2/expenses/expenses/7",
                    {"expense": {"vis_state": 1}}),
                "delete-invoice": ({"id": 7}, "PUT", "accounting/account/a2/invoices/invoices/7",
                    {"invoice": {"vis_state": 1}}),
                "delete-item": ({"id": 7}, "PUT", "accounting/account/a2/items/items/7", {"item": {"vis_state": 1}}),
                "delete-payment": ({"id": 7}, "PUT", "accounting/account/a2/payments/payments/7",
                    {"payment": {"vis_state": 1}}),
                "delete-service": ({"business_id": "b2", "id": 7}, "DELETE", "comments/business/b2/service/7"),
            },
            "ZohoBooks": {
                "delete-bill": ({"bill_id": "b7"}, "DELETE", "books/v3/bills/b7"),
                "delete-invoice": ({"invoice_id": "v7"}, "DELETE", "books/v3/invoices/v7"),
                "delete-payment": ({"payment_id": "y7"}, "DELETE", "books/v3/customerpayments/y7"),
                "delete-salesorder": ({"salesorder_id": "s7"}, "DELETE", "books/v3/salesorders/s7"),
                "email-invoice": ({
                    "invoice_id": "v7",
                    "to_mail_ids": ("ada@example.com", "bob@example.com"),
                    "subject": "Your invoice",
                    "body": "Hello",
                }, "POST", "books/v3/invoices/v7/email", {
                    "to_mail_ids": ("ada@example.com", "bob@example.com"),
                    "subject": "Your invoice",
                    "body": "Hello",
                }),
                "get-bill": ({"bill_id": "b7"}, "GET", "books/v3/bills/b7"),
                "get-contact": ({"contact_id": "c7"}, "GET", "books/v3/contacts/c7"),
                "get-estimate": ({"estimate_id": "e7"}, "GET", "books/v3/estimates/e7"),
                "get-expense": ({"expense_id": "x7"}, "GET", "books/v3/expenses/x7"),
                "get-invoice": ({"invoice_id": "v7"}, "GET", "books/v3/invoices/v7"),
                "get-item": ({"item_id": "i7"}, "GET", "books/v3/items/i7"),
                "get-payment": ({"payment_id": "y7"}, "GET", "books/v3/customerpayments/y7"),
                "get-purchaseorder": ({"purchaseorder_id": "u7"}, "GET", "books/v3/purchaseorders/u7"),
                "get-salesorder": ({"salesorder_id": "s7"}, "GET", "books/v3/salesorders/s7"),
            },
            "ZohoInventory": {
                "delete-contact": ({"contact_id": "c7"}, "DELETE", "inventory/v1/contacts/c7"),
                "delete-contact-person": ({"contact_person_id": "p7"}, "DELETE",
                    "inventory/v1/contacts/contactpersons/p7"),
                "delete-invoice": ({"invoice_id": "v7"}, "DELETE", "inventory/v1/invoices/v7"),
                "delete-item": ({"item_id": "i7"}, "DELETE", "inventory/v1/items/i7"),
                "delete-item-adjustment": ({"inventory_adjustment_id": "j7"}, "DELETE",
                    "inventory/v1/inventoryadjustments/j7"),
                "delete-item-group": ({"group_id": "g7"}, "DELETE", "inventory/v1/itemgroups/g7"),
                "delete-package": ({"package_id": "k7"}, "DELETE", "inventory/v1/packages/k7"),
                "delete-purchase-order": ({"purchaseorder_id": "u7"}, "DELETE", "inventory/v1/purchaseorders/u7"),
                "delete-sales-order": ({"salesorder_id": "s7"}, "DELETE", "inventory/v1/salesorders/s7"),
                "delete-shipment-order": ({"shipment_id": "h7"}, "DELETE", "inventory/v1/shipmentorders/h7"),
                "get-contact": ({"contact_id": "c7"}, "GET", "inventory/v1/contacts/c7"),
                "get-contact-person": ({"contact_id": "c7", "contact_person_id": "p7"}, "GET",
                    "inventory/v1/contacts/c7/contactpersons/p7"),
                "get-invoice": ({"invoice_id": "v7"}, "GET", "inventory/v1/invoices/v7"),
                "get-item": ({"item_id": "i7"}, "GET", "inventory/v1/items/i7"),
                "get-item-adjustment": ({"inventory_adjustment_id": "j7"}, "GET",
                    "inventory/v1/inventoryadjustments/j7"),
                "get-item-group": ({"group_id": "g7"}, "GET", "inventory/v1/itemgroups/g7"),
                "get-package": ({"package_id": "k7"}, "GET", "inventory/v1/packages/k7"),
                "get-purchase-order": ({"purchaseorder_id": "u7"}, "GET", "inventory/v1/purchaseorders/u7"),
                "get-sales-order": ({"salesorder_id": "s7"}, "GET", "inventory/v1/salesorders/s7"),
                "get-shipment-order": ({"shipment_id": "h7"}, "GET", "inventory/v1/shipmentorders/h7"),
                "mark-contact-active": ({"contact_id": "c7", "active": False}, "POST",
                    "inventory/v1/contacts/c7/inactive"),
                "mark-contact-person-primary": ({"contact_person_id": "p7"}, "POST",
                    "inventory/v1/contacts/contactpersons/p7/primary"),
                "mark-item-active": ({"item_id": "i7", "active": True}, "POST", "inventory/v1/items/i7/active"),
                "mark-shipment-delivered": ({"shipment_id": "h7"}, "POST",
                    "inventory/v1/shipmentorders/h7/status/delivered"),
            },
            "ZohoInvoice": {
                "delete-contact": ({"contact_id": "c7"}, "DELETE", "invoice/v3/contacts/c7"),
                "delete-estimate": ({"estimate_id": "e7"}, "DELETE", "invoice/v3/estimates/e7"),
                "delete-expense": ({"expense_id": "x7"}, "DELETE", "invoice/v3/expenses/x7"),
                "delete-invoice": ({"invoice_id": "v7"}, "DELETE", "invoice/v3/invoices/v7"),
                "delete-item": ({"item_id": "i7"}, "DELETE", "invoice/v3/items/i7"),
                "delete-payment": ({"payment_id": "y7"}, "DELETE", "invoice/v3/customerpayments/y7"),
                "delete-recurring-expense": ({"recurring_expense_id": "r7"}, "DELETE",
                    "invoice/v3/recurringexpenses/r7"),
                "email-invoice": ({
                    "invoice_id": "v7",
                    "to_mail_ids": ("ada@example.com",),
                    "subject": "Your invoice",
                    "body": "Hello",
                }, "POST", "invoice/v3/invoices/v7/email", {
                    "to_mail_ids": ("ada@example.com",),
                    "subject": "Your invoice",
                    "body": "Hello",
                }),
                "get-contact": ({"contact_id": "c7"}, "GET", "invoice/v3/contacts/c7"),
                "get-estimate": ({"estimate_id": "e7"}, "GET", "invoice/v3/estimates/e7"),
                "get-expense": ({"expense_id": "x7"}, "GET", "invoice/v3/expenses/x7"),
                "get-invoice": ({"invoice_id": "v7"}, "GET", "invoice/v3/invoices/v7"),
                "get-item": ({"item_id": "i7"}, "GET", "invoice/v3/items/i7"),
                "get-payment": ({"payment_id": "y7"}, "GET", "invoice/v3/customerpayments/y7"),
                "get-project": ({"project_id": "t7"}, "GET", "invoice/v3/projects/t7"),
                "get-recurring-expense": ({"recurring_expense_id": "r7"}, "GET", "invoice/v3/recurringexpenses/r7"),
                "get-recurring-invoice": ({"recurring_invoice_id": "w7"}, "GET", "invoice/v3/recurringinvoices/w7"),
                "mark-contact": ({"contact_id": "c7", "status": "inactive"}, "POST",
                    "invoice/v3/contacts/c7/inactive"),
                "mark-estimate": ({"estimate_id": "e7", "status": "accepted"}, "POST",
                    "invoice/v3/estimates/e7/status/accepted"),
                "mark-invoice": ({"invoice_id": "v7", "status": "void"}, "POST", "invoice/v3/invoices/v7/status/void"),
                "mark-project": ({"project_id": "t7", "status": "active"}, "POST", "invoice/v3/projects/t7/active"),
                "mark-recurring-invoice": ({"recurring_invoice_id": "w7", "status": "stop"}, "POST",
                    "invoice/v3/recurringinvoices/w7/status/stop"),
                "refund-payment": ({
                    "payment_id": "y7",
                    "amount": 5.5,
                    "date": "2026-12-26",
                    "description": "Returned",
                }, "POST", "invoice/v3/customerpayments/y7/refunds", {
                    "amount": 5.5,
                    "date": "2026-12-26",
                    "description": "Returned",
                }),
            },
        };

        #! The actions that create or update a record: a value for each option of the form, and the request
        /** The body of the request has the values as they are here, without the IDs that are in the address; those
            are the fourth element, and the fifth is what the address has before the organization
        */
        const WriteActions = {
            "ZohoBooks": {
                "create-bill": ({
                    "vendor_id": "vi7",
                    "bill_number": "Bill number A",
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "account_id": "ai7",
                            "quantity": 12.5, "rate": 12.5, "unit": "Unit A", "tax_id": "ti7",
                        },
                    ),
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "POST", "books/v3/bills"),
                "create-contact": ({
                    "contact_name": "Contact name A",
                    "contact_type": "customer",
                    "company_name": "Company name A",
                    "contact_persons": (
                        {
                            "salutation": "Salutation A", "first_name": "First name A", "last_name": "Last name A",
                            "email": "ada@example.com", "phone": "Phone A", "mobile": "Mobile A",
                            "designation": "Designation A", "department": "Department A", "is_primary_contact": True,
                        },
                    ),
                    "website": "https://example.com/",
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "payment_terms": 3,
                    "currency_id": "ci7",
                    "notes": "Notes A",
                }, "POST", "books/v3/contacts"),
                "create-estimate": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7",
                        },
                    ),
                    "date": "2026-12-26",
                    "expiry_date": "2027-01-31",
                    "discount": "10%",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                }, "POST", "books/v3/estimates"),
                "create-expense": ({
                    "account_id": "ai7",
                    "paid_through_account_id": "ptai7",
                    "date": "2026-12-26",
                    "amount": 12.5,
                    "description": "Description A",
                    "vendor_id": "vi7",
                    "reference_number": "Reference number A",
                    "is_billable": True,
                    "customer_id": "ci7",
                }, "POST", "books/v3/expenses"),
                "create-invoice": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                        {"item_id": "ii8"},
                    ),
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "payment_terms": 3,
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "invoice_number": "Invoice number A",
                    "is_discount_before_tax": True,
                    "shipping_charge": 12.5,
                    "adjustment": 12.5,
                    "adjustment_description": "Adjustment description A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "books/v3/invoices", NOTHING, "ignore_auto_number_generation=true"),
                "create-item": ({
                    "name": "Item name A",
                    "rate": 12.5,
                    "description": "Description A",
                    "sku": "SKU A",
                    "product_type": "goods",
                    "is_taxable": True,
                    "tax_id": "ti7",
                }, "POST", "books/v3/items"),
                "create-payment": ({
                    "customer_id": "ci7",
                    "payment_mode": "cash",
                    "amount": 12.5,
                    "date": "2026-12-26",
                    "invoices": (
                        {"invoice_id": "ii7", "amount_applied": 12.5},
                        {"invoice_id": "ii8", "amount_applied": 7.25},
                    ),
                    "reference_number": "Reference number A",
                    "description": "Description A",
                    "account_id": "ai7",
                }, "POST", "books/v3/customerpayments"),
                "create-salesorder": ({
                    "customer_id": "ci7",
                    "date": "2026-12-26",
                    "shipment_date": "2027-01-02",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                    ),
                    "discount": "10%",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                    "delivery_method": "Delivery method A",
                }, "POST", "books/v3/salesorders"),
                "update-bill": ({
                    "bill_id": "bi9",
                    "vendor_id": "vi7",
                    "bill_number": "Bill number A",
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "account_id": "ai7", "quantity": 12.5, "rate": 12.5,
                            "unit": "Unit A", "tax_id": "ti7",
                        },
                    ),
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "PUT", "books/v3/bills/bi9", "bill_id"),
                "update-contact": ({
                    "contact_id": "ci9",
                    "contact_name": "Contact name A",
                    "contact_type": "customer",
                    "company_name": "Company name A",
                    "contact_persons": (
                        {
                            "contact_person_id": "cpi7", "salutation": "Salutation A", "first_name": "First name A",
                            "last_name": "Last name A", "email": "ada@example.com", "phone": "Phone A",
                            "mobile": "Mobile A", "designation": "Designation A", "department": "Department A",
                            "is_primary_contact": True,
                        },
                    ),
                    "website": "https://example.com/",
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "payment_terms": 3,
                    "currency_id": "ci7",
                    "notes": "Notes A",
                }, "PUT", "books/v3/contacts/ci9", "contact_id"),
                "update-estimate": ({
                    "estimate_id": "ei9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "quantity": 12.5, "rate": 12.5, "unit": "Unit A",
                            "discount": "10%", "tax_id": "ti7",
                        },
                    ),
                    "date": "2026-12-26",
                    "expiry_date": "2027-01-31",
                    "discount": "10%",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                }, "PUT", "books/v3/estimates/ei9", "estimate_id"),
                "update-expense": ({
                    "expense_id": "ei9",
                    "account_id": "ai7",
                    "paid_through_account_id": "ptai7",
                    "date": "2026-12-26",
                    "amount": 12.5,
                    "description": "Description A",
                    "vendor_id": "vi7",
                    "reference_number": "Reference number A",
                    "is_billable": True,
                    "customer_id": "ci7",
                }, "PUT", "books/v3/expenses/ei9", "expense_id"),
                "update-invoice": ({
                    "invoice_id": "ii9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                        {"item_id": "ii8"},
                    ),
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "payment_terms": 3,
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "invoice_number": "Invoice number A",
                    "is_discount_before_tax": True,
                    "shipping_charge": 12.5,
                    "adjustment": 12.5,
                    "adjustment_description": "Adjustment description A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "books/v3/invoices/ii9", "invoice_id", "ignore_auto_number_generation=true"),
                "update-payment": ({
                    "payment_id": "pi9",
                    "customer_id": "ci7",
                    "payment_mode": "cash",
                    "amount": 12.5,
                    "date": "2026-12-26",
                    "invoices": (
                        {"invoice_id": "ii7", "amount_applied": 12.5},
                        {"invoice_id": "ii8", "amount_applied": 7.25},
                    ),
                    "reference_number": "Reference number A",
                    "description": "Description A",
                    "account_id": "ai7",
                }, "PUT", "books/v3/customerpayments/pi9", "payment_id"),
                "update-salesorder": ({
                    "salesorder_id": "si9",
                    "customer_id": "ci7",
                    "date": "2026-12-26",
                    "shipment_date": "2027-01-02",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "quantity": 12.5, "rate": 12.5, "unit": "Unit A",
                            "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                    ),
                    "discount": "10%",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                    "delivery_method": "Delivery method A",
                }, "PUT", "books/v3/salesorders/si9", "salesorder_id"),
            },
            "ZohoInventory": {
                "create-contact": ({
                    "contact_name": "Contact name A",
                    "company_name": "Company name A",
                    "contact_type": "customer",
                    "payment_terms": 3,
                    "currency_id": "ci7",
                    "website": "https://example.com/",
                    "notes": "Notes A",
                    "contact_persons": (
                        {
                            "salutation": "Salutation A", "first_name": "First name A", "last_name": "Last name A",
                            "email": "ada@example.com", "phone": "Phone A", "mobile": "Mobile A",
                            "is_primary_contact": True,
                        },
                    ),
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State or province A", "zip": "ZIP A", "country": "Country A",
                    },
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State or province A", "zip": "ZIP A", "country": "Country A",
                    },
                }, "POST", "inventory/v1/contacts"),
                "create-contact-person": ({
                    "contact_id": "ci7",
                    "first_name": "First name A",
                    "last_name": "Last name A",
                    "salutation": "Salutation A",
                    "email": "ada@example.com",
                    "phone": "Phone A",
                    "mobile": "Mobile A",
                    "designation": "Designation A",
                    "department": "Department A",
                }, "POST", "inventory/v1/contacts/contactpersons"),
                "create-invoice": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7",
                            "salesorder_item_id": "sii7",
                        },
                    ),
                    "invoice_number": "Invoice number A",
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "payment_terms": 3,
                    "discount": "10%",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                }, "POST", "inventory/v1/invoices", NOTHING, "ignore_auto_number_generation=true"),
                "create-item": ({
                    "name": "Name A",
                    "rate": 12.5,
                    "description": "Description A",
                    "sku": "SKU A",
                    "unit": "Unit A",
                    "item_type": "inventory",
                    "purchase_rate": 12.5,
                    "purchase_description": "Purchase description A",
                    "purchase_account_id": "pai7",
                    "inventory_account_id": "iai7",
                    "reorder_level": 12.5,
                    "vendor_id": "vi7",
                }, "POST", "inventory/v1/items"),
                "create-item-adjustment": ({
                    "date": "2026-12-26",
                    "reason": "Reason A",
                    "adjustment_type": "quantity",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A",
                            "quantity_adjusted": 12.5, "item_total": 12.5, "unit": "Unit A",
                            "adjustment_account_id": "aai7",
                        },
                    ),
                    "description": "Description A",
                    "reference_number": "Reference number A",
                }, "POST", "inventory/v1/inventoryadjustments"),
                "create-item-group": ({
                    "group_name": "Group name A",
                    "unit": "Unit A",
                    "description": "Description A",
                    "manufacturer": "Manufacturer A",
                    "brand": "Brand A",
                    "attribute_name1": "Attribute A",
                    "items": (
                        {
                            "name": "Name A", "rate": 12.5, "purchase_rate": 12.5, "sku": "SKU A",
                            "attribute_option_name1": "Attribute option A", "reorder_level": 12.5,
                            "initial_stock": 12.5, "initial_stock_rate": 12.5,
                        },
                    ),
                }, "POST", "inventory/v1/itemgroups"),
                "create-package": ({
                    "salesorder_id": "si7",
                    "date": "2026-12-26",
                    "line_items": ({"so_line_item_id": "slii7", "quantity": 12.5},),
                    "notes": "Notes A",
                    "package_number": "Package number A",
                }, "POST", "inventory/v1/packages", "salesorder_id", "salesorder_id=si7"),
                "create-purchase-order": ({
                    "vendor_id": "vi7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "account_id": "ai7",
                            "quantity": 12.5, "rate": 12.5, "unit": "Unit A", "tax_id": "ti7",
                        },
                    ),
                    "purchaseorder_number": "Purchase order number A",
                    "date": "2026-12-26",
                    "delivery_date": "2027-01-02",
                    "reference_number": "Reference number A",
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "POST", "inventory/v1/purchaseorders", NOTHING, "ignore_auto_number_generation=true"),
                "create-sales-order": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "tax_id": "ti7",
                        },
                    ),
                    "salesorder_number": "Sales order number A",
                    "date": "2026-12-26",
                    "shipment_date": "2027-01-02",
                    "reference_number": "Reference number A",
                    "discount": "10%",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "POST", "inventory/v1/salesorders", NOTHING, "ignore_auto_number_generation=true"),
                "create-shipment-order": ({
                    "shipment_number": "Shipment number A",
                    "date": "2026-12-26",
                    "delivery_method": "Delivery method A",
                    "salesorder_id": "si7",
                    "package_ids": ("pi7", "pi8"),
                    "tracking_number": "Tracking number A",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                }, "POST", "inventory/v1/shipmentorders",
                    ("package_ids", "salesorder_id"), "package_ids=pi7,pi8&salesorder_id=si7"),
                "update-contact": ({
                    "contact_id": "ci9",
                    "contact_name": "Contact name A",
                    "company_name": "Company name A",
                    "contact_type": "customer",
                    "payment_terms": 3,
                    "currency_id": "ci7",
                    "website": "https://example.com/",
                    "notes": "Notes A",
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State or province A", "zip": "ZIP A", "country": "Country A",
                    },
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State or province A", "zip": "ZIP A", "country": "Country A",
                    },
                }, "PUT", "inventory/v1/contacts/ci9", "contact_id"),
                "update-contact-person": ({
                    "contact_person_id": "cpi9",
                    "contact_id": "ci7",
                    "first_name": "First name A",
                    "last_name": "Last name A",
                    "salutation": "Salutation A",
                    "email": "ada@example.com",
                    "phone": "Phone A",
                    "mobile": "Mobile A",
                    "designation": "Designation A",
                    "department": "Department A",
                }, "PUT", "inventory/v1/contacts/contactpersons/cpi9", "contact_person_id"),
                "update-invoice": ({
                    "invoice_id": "ii9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "quantity": 12.5, "rate": 12.5, "unit": "Unit A",
                            "discount": "10%", "tax_id": "ti7",
                        },
                    ),
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "payment_terms": 3,
                    "discount": "10%",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "reference_number": "Reference number A",
                }, "PUT", "inventory/v1/invoices/ii9", "invoice_id"),
                "update-item": ({
                    "item_id": "ii9",
                    "name": "Name A",
                    "rate": 12.5,
                    "description": "Description A",
                    "sku": "SKU A",
                    "unit": "Unit A",
                    "purchase_rate": 12.5,
                    "purchase_description": "Purchase description A",
                    "reorder_level": 12.5,
                    "vendor_id": "vi7",
                }, "PUT", "inventory/v1/items/ii9", "item_id"),
                "update-item-group": ({
                    "group_id": "gi9",
                    "group_name": "Group name A",
                    "unit": "Unit A",
                    "description": "Description A",
                    "manufacturer": "Manufacturer A",
                    "brand": "Brand A",
                    "attribute_name1": "Attribute A",
                    "items": (
                        {
                            "name": "Name A", "rate": 12.5, "purchase_rate": 12.5, "sku": "SKU A",
                        },
                    ),
                }, "PUT", "inventory/v1/itemgroups/gi9", "group_id"),
                "update-package": ({
                    "package_id": "pi9",
                    "date": "2026-12-26",
                    "line_items": ({"line_item_id": "lii7", "so_line_item_id": "slii7", "quantity": 12.5},),
                    "notes": "Notes A",
                    "package_number": "Package number A",
                }, "PUT", "inventory/v1/packages/pi9", "package_id"),
                "update-purchase-order": ({
                    "purchaseorder_id": "pi9",
                    "vendor_id": "vi7",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "account_id": "ai7", "quantity": 12.5, "rate": 12.5,
                            "unit": "Unit A", "tax_id": "ti7",
                        },
                    ),
                    "purchaseorder_number": "Purchase order number A",
                    "date": "2026-12-26",
                    "delivery_date": "2027-01-02",
                    "expected_delivery_date": "2027-01-03",
                    "reference_number": "Reference number A",
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "PUT", "inventory/v1/purchaseorders/pi9", "purchaseorder_id",
                    "ignore_auto_number_generation=true"),
                "update-sales-order": ({
                    "salesorder_id": "si9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "line_item_id": "lii7", "item_id": "ii7", "name": "Name A",
                            "description": "Description A", "quantity": 12.5, "rate": 12.5, "unit": "Unit A",
                            "tax_id": "ti7",
                        },
                    ),
                    "salesorder_number": "Sales order number A",
                    "date": "2026-12-26",
                    "shipment_date": "2027-01-02",
                    "reference_number": "Reference number A",
                    "discount": "10%",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                    "terms": "Terms A",
                }, "PUT", "inventory/v1/salesorders/si9", "salesorder_id", "ignore_auto_number_generation=true"),
                "update-shipment-order": ({
                    "shipment_id": "si9",
                    "shipment_number": "Shipment number A",
                    "date": "2026-12-26",
                    "delivery_method": "Delivery method A",
                    "salesorder_id": "si7",
                    "package_ids": ("pi7", "pi8"),
                    "tracking_number": "Tracking number A",
                    "shipping_charge": 12.5,
                    "notes": "Notes A",
                }, "PUT", "inventory/v1/shipmentorders/si9",
                    ("shipment_id", "package_ids", "salesorder_id"), "package_ids=pi7,pi8&salesorder_id=si7"),
            },
            "ZohoInvoice": {
                "create-contact": ({
                    "contact_name": "Contact name A",
                    "company_name": "Company name A",
                    "contact_persons": (
                        {
                            "salutation": "Salutation A", "first_name": "First name A", "last_name": "Last name A",
                            "email": "ada@example.com", "phone": "Phone A", "mobile": "Mobile A",
                            "is_primary_contact": True,
                        },
                    ),
                    "website": "https://example.com/",
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "payment_terms": 3,
                    "notes": "Notes A",
                    "currency_id": "ci7",
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/contacts"),
                "create-estimate": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7",
                        },
                        {"item_id": "ii8", "quantity": 7.25, "rate": 7.25},
                    ),
                    "date": "2026-12-26",
                    "expiry_date": "2027-01-31",
                    "reference_number": "Reference number A",
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms & conditions A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "estimate_number": "Estimate number A",
                    "project_id": "pi7",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/estimates", NOTHING, "ignore_auto_number_generation=true"),
                "create-expense": ({
                    "account_id": "ai7",
                    "amount": 12.5,
                    "reference_number": "Reference number A",
                    "date": "2026-12-26",
                    "description": "Description A",
                    "customer_id": "ci7",
                    "project_id": "pi7",
                    "tax_id": "ti7",
                    "is_billable": True,
                    "currency_id": "ci7",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/expenses"),
                "create-invoice": ({
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                        {"item_id": "ii8", "quantity": 7.25, "rate": 7.25},
                    ),
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "payment_terms": 3,
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "project_id": "pi7",
                    "invoice_number": "Invoice number A",
                    "is_discount_before_tax": True,
                    "shipping_charge": 12.5,
                    "adjustment": 12.5,
                    "adjustment_description": "Adjustment description A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/invoices", NOTHING, "ignore_auto_number_generation=true"),
                "create-item": ({
                    "name": "Item name A",
                    "rate": 12.5,
                    "description": "Description A",
                    "sku": "SKU A",
                    "tax_id": "ti7",
                    "product_type": "goods",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/items"),
                "create-payment": ({
                    "customer_id": "ci7",
                    "payment_mode": "cash",
                    "amount": 12.5,
                    "date": "2026-12-26",
                    "invoices": (
                        {"invoice_id": "ii7", "amount_applied": 12.5},
                        {"invoice_id": "ii8", "amount_applied": 7.25},
                    ),
                    "description": "Description A",
                    "reference_number": "Reference number A",
                    "bank_charges": 12.5,
                    "exchange_rate": 12.5,
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/customerpayments"),
                "create-project": ({
                    "project_name": "Project name A",
                    "customer_id": "ci7",
                    "billing_type": "fixed_cost_for_project",
                    "user_id": "ui7",
                    "description": "Description A",
                    "rate": "Rate A",
                    "budget_type": "total_project_cost",
                    "budget_hours": "Budget hours A",
                    "budget_amount": "Budget amount A",
                }, "POST", "invoice/v3/projects"),
                "create-recurring-expense": ({
                    "account_id": "ai7",
                    "recurrence_name": "Profile name A",
                    "start_date": "2026-12-26",
                    "recurrence_frequency": "days",
                    "repeat_every": "Interval count A",
                    "amount": 12.5,
                    "end_date": "2027-12-26",
                    "customer_id": "ci7",
                    "project_id": "pi7",
                    "tax_id": "ti7",
                    "is_billable": True,
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/recurringexpenses"),
                "create-recurring-invoice": ({
                    "customer_id": "ci7",
                    "recurrence_name": "Profile name A",
                    "recurrence_frequency": "days",
                    "repeat_every": 3,
                    "start_date": "2026-12-26",
                    "end_date": "2027-12-26",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 3,
                            "rate": 12.5, "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                    ),
                    "reference_number": "Reference number A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/recurringinvoices"),
                "update-contact": ({
                    "contact_id": "ci9",
                    "contact_name": "Contact name A",
                    "company_name": "Company name A",
                    "contact_persons": (
                        {
                            "salutation": "Salutation A", "first_name": "First name A", "last_name": "Last name A",
                            "email": "ada@example.com", "phone": "Phone A", "mobile": "Mobile A",
                            "is_primary_contact": True,
                        },
                    ),
                    "website": "https://example.com/",
                    "billing_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "payment_terms": 3,
                    "notes": "Notes A",
                    "currency_id": "ci7",
                    "shipping_address": {
                        "attention": "Attention to A", "address": "Address A", "street2": "Street 2 A",
                        "city": "City A", "state": "State A", "zip": "ZIP A", "country": "Country A",
                        "phone": "Phone A", "fax": "Fax A",
                    },
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/contacts/ci9", "contact_id"),
                "update-estimate": ({
                    "estimate_id": "ei9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7",
                        },
                        {"item_id": "ii8", "quantity": 7.25, "rate": 7.25},
                    ),
                    "date": "2026-12-26",
                    "expiry_date": "2027-01-31",
                    "reference_number": "Reference number A",
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms & conditions A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "estimate_number": "Estimate number A",
                    "project_id": "pi7",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/estimates/ei9", "estimate_id", "ignore_auto_number_generation=true"),
                "update-expense": ({
                    "expense_id": "ei9",
                    "account_id": "ai7",
                    "amount": 12.5,
                    "reference_number": "Reference number A",
                    "date": "2026-12-26",
                    "description": "Description A",
                    "customer_id": "ci7",
                    "project_id": "pi7",
                    "tax_id": "ti7",
                    "is_billable": True,
                    "currency_id": "ci7",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/expenses/ei9", "expense_id"),
                "update-invoice": ({
                    "invoice_id": "ii9",
                    "customer_id": "ci7",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 12.5,
                            "rate": 12.5, "unit": "Unit A", "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                        {"item_id": "ii8", "rate": 7.25},
                    ),
                    "date": "2026-12-26",
                    "due_date": "2027-01-25",
                    "reference_number": "Reference number A",
                    "payment_terms": 3,
                    "discount": "10%",
                    "discount_type": "entity_level",
                    "notes": "Notes A",
                    "terms": "Terms A",
                    "salesperson_name": "Salesperson A",
                    "template_id": "ti7",
                    "project_id": "pi7",
                    "invoice_number": "Invoice number A",
                    "is_discount_before_tax": True,
                    "shipping_charge": 12.5,
                    "adjustment": 12.5,
                    "adjustment_description": "Adjustment description A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/invoices/ii9", "invoice_id", "ignore_auto_number_generation=true"),
                "update-item": ({
                    "item_id": "ii9",
                    "name": "Item name A",
                    "rate": 12.5,
                    "description": "Description A",
                    "sku": "SKU A",
                    "tax_id": "ti7",
                    "product_type": "goods",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/items/ii9", "item_id"),
                "update-payment": ({
                    "payment_id": "pi9",
                    "customer_id": "ci7",
                    "payment_mode": "cash",
                    "amount": 12.5,
                    "date": "2026-12-26",
                    "invoices": (
                        {"invoice_id": "ii7", "amount_applied": 12.5},
                        {"invoice_id": "ii8", "amount_applied": 7.25},
                    ),
                    "description": "Description A",
                    "reference_number": "Reference number A",
                    "bank_charges": 12.5,
                    "exchange_rate": 12.5,
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/customerpayments/pi9", "payment_id"),
                "update-project": ({
                    "project_id": "pi9",
                    "project_name": "Project name A",
                    "customer_id": "ci7",
                    "billing_type": "fixed_cost_for_project",
                    "user_id": "ui7",
                    "description": "Description A",
                    "rate": "Rate A",
                    "budget_type": "total_project_cost",
                    "budget_hours": "Budget hours A",
                    "budget_amount": "Budget amount A",
                }, "PUT", "invoice/v3/projects/pi9", "project_id"),
                "update-recurring-expense": ({
                    "recurring_expense_id": "rei9",
                    "account_id": "ai7",
                    "recurrence_name": "Profile name A",
                    "start_date": "2026-12-26",
                    "recurrence_frequency": "days",
                    "repeat_every": "Interval count A",
                    "amount": 12.5,
                    "end_date": "2027-12-26",
                    "customer_id": "ci7",
                    "project_id": "pi7",
                    "tax_id": "ti7",
                    "is_billable": True,
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "POST", "invoice/v3/recurringexpenses/rei9", "recurring_expense_id"),
                "update-recurring-invoice": ({
                    "recurring_invoice_id": "rii9",
                    "customer_id": "ci7",
                    "recurrence_name": "Profile name A",
                    "recurrence_frequency": "days",
                    "repeat_every": 3,
                    "start_date": "2026-12-26",
                    "end_date": "2027-12-26",
                    "line_items": (
                        {
                            "item_id": "ii7", "name": "Name A", "description": "Description A", "quantity": 3,
                            "rate": 12.5, "discount": "10%", "tax_id": "ti7", "project_id": "pi7",
                        },
                    ),
                    "reference_number": "Reference number A",
                    "custom_fields": ({"customfield_id": "ci7", "label": "Label A", "value": "Value A"},),
                }, "PUT", "invoice/v3/recurringinvoices/rii9", "recurring_invoice_id"),
            },
        };
    }

    private {
        #! Zoho request providers have the same fields for every set of option values
        bool fixed_request_shape;
        *AbstractDataProvider last_with_fields;

        #! the local server
        HttpServer server;

        #! its handler
        InvoicingServiceHandler handler;

        #! the data provider of each application; the REST clients have an account
        hash<string, AbstractDataProvider> providers;

        #! the data provider of each application; the REST clients have no account
        hash<string, AbstractDataProvider> no_account_providers;
    }

    #! Runs the cases of an application
    /** @param test_app the application: a key of \c Actions
        @param socket_dir private directory kept alive until the server stops, or nothing for TCP
    */
    constructor(string test_app, *FsUtil::TmpDir socket_dir) :
            Test("InvoicingAppRequests Test: " + test_app, "1.0", \ARGV) {
        if (!Actions.hasKey(test_app)) {
            throw "TEST-ERROR", sprintf("unknown application %y; known: %y", test_app, keys Actions);
        }
        fixed_request_shape = test_app =~ /^Zoho/;
        startServer(socket_dir);
        on_exit server.stop();

        hash<auto> all_actions = map {$1.key: $1.value + WriteActions{$1.key}}, Actions.pairIterator();
        foreach hash<auto> app in (all_actions{test_app,}.pairIterator()) {
            # each action has its own test cases, as the first failure ends a test case
            foreach string name in (keys app.value) {
                addTestCase(sprintf("%s %s: sends its values", app.key, name), \sentTest(), (app.key, name));
                addTestCase(sprintf("%s %s: refuses missing and wrong values", app.key, name), \refusedTest(),
                    (app.key, name));
                if (DataProviderActionCatalog::getAppActionEx(app.key, name).action_code == DPAT_FIND_SINGLE) {
                    addTestCase(sprintf("%s %s: the search sends the organization", app.key, name), \searchTest(),
                        (app.key, name));
                }
                addTestCase(sprintf("%s %s: an ID is URL-encoded", app.key, name), \idTest(),
                    (app.key, name));
                addTestCase(sprintf(isFormerAction(app.key, name)
                        ? "%s %s: sends the account that it has"
                        : "%s %s: requires an account", app.key, name),
                    \accountTest(), (app.key, name));
                if (WriteActions{app.key}{name}) {
                    addTestCase(sprintf(isFormerUpdate(app.key, name)
                            ? "%s %s: sends an empty text, date, and list, and no other empty value"
                            : "%s %s: a value that is empty is not sent", app.key, name),
                        \emptyTest(), (app.key, name));
                    addTestCase(sprintf("%s %s: sends dates, numbers, and lists as the API takes them", app.key, name),
                        \valuesTest(), (app.key, name));
                    addTestCase(sprintf("%s %s: sends a value of 0", app.key, name), \zeroTest(), (app.key, name));
                    if (app.key =~ /^Zoho/) {
                        addTestCase(sprintf("%s %s: refuses other fields and wrong types in its parts", app.key, name),
                            \partsTest(), (app.key, name));
                    }
                    addTestCase(sprintf("%s %s: sends all digits of a number", app.key, name), \digitsTest(),
                        (app.key, name));
                }
            }
        }
        if (test_app == "ZohoInventory") {
            addTestCase("ZohoInventory: returns the record of each documented answer", \inventoryAnswerTest());
            addTestCase("ZohoInventory: returns the item group of the documented answer", \itemGroupAnswerTest());
            addTestCase("ZohoInventory: returns the packages of the documented answer", \packageListTest());
            addTestCase("ZohoInventory get-package: returns what the answer has", \packageAnswerTest());
            addTestCase("ZohoInventory create-item-adjustment: sends an adjustment of each type", \adjustmentTest());
            addTestCase("ZohoInventory update-item-group: sends all that an item of a saved action has",
                \updateItemGroupItemTest());
            foreach string name in (("update-contact", "update-invoice", "update-item", "update-item-group",
                    "update-purchase-order", "update-sales-order", "update-shipment-order")) {
                addTestCase(sprintf("ZohoInventory %s: sends the ID with one field and nothing else", name),
                    \oneFieldTest(), name);
            }
            foreach string name in (keys FormerInventoryOptions) {
                addTestCase(sprintf("ZohoInventory %s: keeps its former options and requires no others", name),
                    \formerOptionsTest(), name);
                addTestCase(sprintf("ZohoInventory %s: a saved action goes on as before", name), \savedActionTest(),
                    name);
            }
            addTestCase("ZohoInventory update-shipment-order: sends the documented fields if all are given",
                \shipmentDocumentedFieldsTest());
        }
        if (test_app == "ZohoInvoice") {
            addTestCase("ZohoInvoice refund-payment: sends the date that is given", \refundDateTest());
            foreach string name in (keys ListActions) {
                addTestCase(sprintf("ZohoInvoice %s: sends the organization that is chosen", name), \listTest(), name);
                addTestCase(sprintf("ZohoInvoice %s: gets a record of the list", GetActions{name}), \recordOfListTest(),
                    (name, GetActions{name}));
            }
        }
        addTestCase(test_app + ": each action that makes a request has an output type", \outputTypeTest(), test_app);
        # the forms of FreshBooks have no lists of records
        if (test_app != "FreshBooks") {
            addTestCase(test_app + ": the lists in the forms depend on the organization", \formTest(), test_app);
            addTestCase(test_app + ": the lists in the forms have the records of the organization that is chosen",
                \formListsTest(), test_app);
        }

        set_return_value(main());
    }

    private startServer(*FsUtil::TmpDir socket_dir) {
        server = new HttpServer(<HttpServerOptionInfo>{
            "logger": new Logger("server", LoggerLevel::getLevelError()),
        });
        handler = new InvoicingServiceHandler();
        server.setHandler("invoicing", "", NOTHING, handler);
        server.setDefaultHandler("invoicing", handler);
        # Keep the HTTP exchange local to a private socket. A TCP request needs a client ownership check
        # against the system socket table each time. Use loopback if the socket name would be too long.
        string url;
        if (socket_dir && PlatformOS != "Windows" && socket_dir.path.size() < 96) {
            string path = socket_dir.path + "/http";
            server.addListener(<HttpListenerOptionInfo>{"node": path});
            url = "http://socket=" + encode_url(path, True);
        } else {
            url = "http://127.0.0.1:"
                + server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        }

        # the clients have an account of their own, so that a request without the account of the action is seen
        providers = getProviders(url, {"account_id": "a1", "business_id": "b1"}, {"organization_id": "o1"});
        no_account_providers = getProviders(url);
    }

    #! Returns the data provider of each application
    /** @param url the URL of the local server
        @param freshbooks the account options of the client of FreshBooks
        @param zoho the account option of the clients of the Zoho applications
    */
    private static hash<string, AbstractDataProvider> getProviders(string url, *hash<auto> freshbooks,
            *hash<auto> zoho) {
        hash<auto> opts = {"url": url, "token": "t"};
        return {
            "FreshBooks": new FreshBooksDataProvider::FreshBooksDataProvider({
                "freshbooksrestclient": new FreshBooksRestClient::FreshBooksRestClientIo(opts + freshbooks),
            }),
            "ZohoBooks": new ZohoBooksDataProvider::ZohoBooksDataProvider({
                "zohobooksrestclient": new ZohoBooksRestClient::ZohoBooksRestClientIo(opts + zoho),
            }),
            "ZohoInventory": new ZohoInventoryDataProvider::ZohoInventoryDataProvider({
                "zohoinventoryrestclient": new ZohoInventoryRestClient::ZohoInventoryRestClientIo(opts + zoho),
            }),
            "ZohoInvoice": new ZohoInvoiceDataProvider::ZohoInvoiceDataProvider({
                "zohoinvoicerestclient": new ZohoInvoiceRestClient::ZohoInvoiceRestClientIo(opts + zoho),
            }),
        };
    }

    #! Returns the data provider of an action
    private AbstractDataProvider getProvider(string app, hash<DataProviderActionInfo> action) {
        AbstractDataProvider rv = providers{app};
        map rv = rv.getChildProviderEx($1), action.path[1..].split("/");
        return rv;
    }

    #! Returns the data providers of an action: the one with its name and, if the action is a search, that of the search
    private list<AbstractDataProvider> getActionProviders(string app, string name, bool account = True) {
        hash<string, AbstractDataProvider> all = account ? providers : no_account_providers;
        list<AbstractDataProvider> rv = (all{app}.getChildProviderEx(name),);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        if (action.action_code == DPAT_FIND_SINGLE) {
            AbstractDataProvider search = all{app};
            map search = search.getChildProviderEx($1), action.path[1..].split("/");
            rv += search;
        }
        return rv;
    }

    #! Returns @ref True for an action of Zoho Inventory that could send its request in version 1.5, too
    private static bool isFormerAction(string app, string name) {
        return app == "ZohoInventory" && exists FormerInventoryOptions{name};
    }

    #! Returns @ref True for such an action that updates a record: it sends an empty text, date, and list
    private static bool isFormerUpdate(string app, string name) {
        return isFormerAction(app, name) && name =~ /^update-/;
    }

    #! Returns what an action sends for a value that is empty
    /** @param app the application
        @param name the action
        @param field the field with the value
        @param value the value

        @return a hash with the key \c sent, or @ref nothing if the field is left out of the request
    */
    private static *hash<auto> getSentEmptyValue(string app, string name, AbstractDataField field, auto value) {
        if (!isFormerUpdate(app, name)) {
            return;
        }
        int code = field.getType().getBaseTypeCode();
        switch (value.typeCode()) {
            case NT_STRING:
                if (code != NT_STRING || field.getAllowedValues() || field.getName() == "discount") {
                    return;
                }
                # an ID and a date have no whitespace
                return {"sent": field.getName() =~ /_id$|(^|_)date$/ ? "" : value};
            case NT_LIST:
                return code == NT_LIST && !value ? {"sent": ()} : NOTHING;
            case NT_HASH:
                if (code != NT_HASH) {
                    return;
                }
                *hash<auto> given = map {$1.key: $1.value}, value.pairIterator(), exists $1.value;
                return given || !value ? {"sent": given ?? {}} : NOTHING;
        }
    }

    #! Makes a request with the given option values as an application does
    /** The option values are the request if the request type has fields; the value of a type without fields is the
        option \c data.  A provider without requests is used for a search.
    */
    private auto request(AbstractDataProvider prov, hash<auto> options) {
        if (!prov.supportsRequest()) {
            return prov.searchSingleRecordWithOptions(options);
        }
        # The Zoho providers build a new type for every lookup. Keep only the choice of argument for
        # consecutive requests on the same provider. doRequest still validates every value independently.
        if (!fixed_request_shape || last_with_fields !== prov) {
            if (!prov.getRequestTypeWithOptions(options).getFields()) {
                return prov.doRequest(options."data");
            }
            last_with_fields = prov;
        }
        return prov.doRequest(options);
    }

    #! Returns the options of an action, with the account
    private static hash<auto> getOptions(string app, hash<DataProviderActionInfo> action, hash<auto> values) {
        return (map {$1.key: $1.value}, AccountOptions{app}.pairIterator(), action.options{$1.key}) + values;
    }

    #! Returns the option values of an action and the request that it sends
    /** @return the option values, the method, the address, the body, and what the address has before the organization
    */
    private static list<auto> getExpected(string app, string name) {
        *list<auto> write = WriteActions{app}{name};
        return write
            ? (write[0], write[1], write[2], write[3] ? write[0] - write[3] : write[0], write[4])
            : Actions{app}{name};
    }

    #! The action sends one request with the values
    private sentTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        # the test gives a value for each option that must have one
        assertEq((), (map $1.key, action.options.pairIterator(), $1.value.required && !exists options{$1.key}),
            "all required options have a value");
        if (WriteActions{app}{name}) {
            assertEq((), keys (action.options - keys options), "the test has a value for each option");
        }
        # a form makes a time in the time zone of the user of such an option, which can have another date in UTC
        assertEq((), (map $1.key, action.options.pairIterator(), $1.value.type.getBaseTypeCode() == NT_DATE),
            "no option has a date type");

        # an action that finds one record is a search; there is also a provider for its request, with its name
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        handler.requests = ();
        auto rv;
        if (action.action_code == DPAT_FIND_SINGLE) {
            rv = getProvider(app, action).searchSingleRecordWithOptions(options);
            checkRequest(app, expected);
            assertEq(handler.requests[0].path, rv.answer, "the record is found");
            # the ID is what makes it a search for one record
            handler.requests = ();
            getProvider(app, action).searchRecordsWithOptions({}).next();
            assertEq((expected[2].split("/")[0..2].join("/") + "?organization_id=o1",),
                (map $1.path, handler.requests), "a search without an ID is a search for all records");
            handler.requests = ();
        } else {
            assertEq(DPAT_API, action.action_code, action.action);
            assertEq(prov.className(), getProvider(app, action).className(), "data provider");
        }
        rv = request(prov, options);
        checkRequest(app, expected);
        if (expected[1] == "GET" || WriteActions{app}{name}) {
            assertEq(handler.requests[0].path, rv.answer, "the record is returned");
        }

        *hash<string, AbstractDataField> fields = prov.getRequestType().getFields();
        assertEq((), (select keys options, !fields{$1}), "the request type has all values");
        assertTrue(prov.getResponseType().getFields().size() > 0, "the response type has fields");
    }

    #! An action that finds one record runs as a search, which sends the organization of its options
    /** The REST client has no organization of its own, as that of a connection has none; so the organization in the
        address and in the headers can only be the one of the options
    */
    private searchTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<auto> options = getOptions(app, DataProviderActionCatalog::getAppActionEx(app, name), expected[0]);
        AbstractDataProvider search = getActionProviders(app, name, False)[1];
        assertFalse(search.supportsRequest(), "the data provider of the search");
        foreach string organization in (("o2", "o3")) {
            handler.requests = ();
            *hash<auto> rv = search.searchSingleRecordWithOptions(options + {"organization_id": organization});
            checkRequest(app, expected, organization);
            assertEq(handler.requests[0].path, rv.answer, "the record is found");
        }
    }

    #! An action that lists records sends the organization of its options, or that of the REST client if there is none
    private listTest(string name) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInvoice", name);
        assertEq(DPAT_FIND, action.action_code, name);
        assertTrue(action.options.organization_id.required, "the organization is required in the form");

        # the client of a connection has no organization
        foreach hash<auto> client in (({"providers": no_account_providers}, {"providers": providers, "id": "o1"})) {
            AbstractDataProvider prov = client.providers.ZohoInvoice;
            map prov = prov.getChildProviderEx($1), action.path[1..].split("/");
            foreach auto organization in (("o2", "o3", " o2\n", SpecialId)) {
                listed(prov, name, {"organization_id": organization}, trim(organization));
            }
            # an ID that another step has read as a number
            listed(prov, name, {"organization_id": 460000000026049}, "460000000026049");
            listed(prov, name, {"organization_id": "o2", "page": 2}, "o2", "page=2&");
            listed(prov, name, {}, client.id);
            foreach auto value in ((NOTHING, "", " ", "\t\r\n")) {
                listed(prov, name, {"organization_id": value}, client.id);
            }
        }
    }

    #! Reads a list and checks the request
    private listed(AbstractDataProvider prov, string name, hash<auto> options, *string organization,
            string query = "") {
        # records are read one by one or in blocks
        foreach bool bulk in ((False, True)) {
            handler.requests = ();
            if (bulk) {
                prov.searchRecordsBulkWithOptions(options).getValue();
            } else {
                prov.searchRecordsWithOptions(options).next();
            }
            checkListRequest(name, organization, query, sprintf("%y, organization %y, bulk %y", options, organization,
                bulk));
        }
    }

    #! Checks the one request received for a list
    private checkListRequest(string name, *string organization, string query, string what) {
        assertEq(1, handler.requests.size(), what + ": one request");
        assertEq("GET", handler.requests[0].method, what);
        assertEq(ListActions{name} + (organization
            ? "?" + query + "organization_id=" + encode_url(organization, True)
            : ""), handler.requests[0].path, what + ": the address");
        assertEq(organization, handler.requests[0].organization, what + ": the header");
    }

    #! The ID of a record in a list, or in the list of the form, gets the record with the same organization
    private recordOfListTest(string list_action, string get_action) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInvoice", get_action);
        string option = (keys (action.options - "organization_id"))[0];
        string address = ListActions{list_action};
        AbstractDataProvider list_prov = no_account_providers.ZohoInvoice;
        map list_prov = list_prov.getChildProviderEx($1),
            DataProviderActionCatalog::getAppActionEx("ZohoInvoice", list_action).path[1..].split("/");
        foreach string organization in (("o2", "o3")) {
            AbstractDataProviderRecordIterator i = list_prov.searchRecordsWithOptions({
                "organization_id": organization,
            });
            assertTrue(i.next(), "the list has a record");
            list<auto> ids = (i.getValue(){option},);
            if (*string type = action.options{option}.ref_data) {
                *list<hash<AllowedValueInfo>> values = getActionProviders("ZohoInvoice", get_action, False)[1]
                    .getReferenceData(type, {"organization_id": organization});
                assertEq(1, values.size(), "the list of the form has a record");
                ids += values[0].value;
            }
            foreach auto id in (ids) {
                assertEq("460000-" + organization, id, "the ID of the record");
                foreach AbstractDataProvider prov in (getActionProviders("ZohoInvoice", get_action, False)) {
                    handler.requests = ();
                    request(prov, {"organization_id": organization, option: id});
                    checkRequest("ZohoInvoice", ({}, "GET", address + "/" + id, NOTHING), organization);
                }
            }
        }
    }

    #! A form gets its lists again when another organization is chosen
    private formTest(string app) {
        int lists;
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActionsEx(app)) {
            *list<string> names = map $1.key, action.options.pairIterator(),
                $1.value.ref_data && $1.value.ref_data != "organizations";
            if (!names) {
                continue;
            }
            lists += names.size();
            hash<ActionOptionInfo> organization = action.options.organization_id;
            assertTrue(organization.has_dependents, action.action + ": other options depend on the organization");
            assertEq(("refetch",), organization.on_change, action.action + ": the lists are read again");
            assertEq((), (select names, action.options{$1}.depends_on != ("organization_id",)),
                action.action + ": the options that depend on the organization");
        }
        assertTrue(lists > 30, sprintf("%d options with lists", lists));
    }

    #! The lists of a form have the records of the organization that is chosen
    private formListsTest(string app) {
        *hash<string, bool> types = providers{app}.getSupportedReferenceData();
        remove types.organizations;
        assertTrue(types.size() >= 8, sprintf("%d lists", types.size()));
        map formListTest(app, $1), keys types;
    }

    #! Checks one list, also without an organization: it has the records of the one of the REST client then
    private formListTest(string app, string type) {
        # the client of a connection has no organization
        foreach hash<auto> client in (({"providers": no_account_providers}, {"providers": providers, "id": "o1"})) {
            AbstractDataProvider prov = client.providers{app};
            foreach *string organization in (("o2", "o3", NOTHING)) {
                handler.requests = ();
                *list<hash<AllowedValueInfo>> values = prov.getReferenceData(type,
                    organization ? {"organization_id": organization} : NOTHING);
                *string expected = organization ?? client.id;
                string what = sprintf("%s: organization %y, client %y", type, organization, client.id);
                assertTrue(handler.requests.size() > 0, what + ": a request");
                foreach hash<auto> request in (handler.requests) {
                    assertEq(expected ? ("organization_id=" + expected,) : (),
                        (select (request.path.split("?")[1] ?? "").split("&"), $1 =~ /^organization_id/),
                        what + ": the address");
                    assertEq(app == "ZohoInvoice" ? expected : NOTHING, request.organization, what + ": the header");
                }
                # a currency has its code as the value in two of the applications
                if (type != "currencies") {
                    assertEq(("460000-" + (expected ?? "none"),), (map $1.value, values), what + ": the values");
                }
            }
        }
    }

    #! Checks the one request received
    /** @param app the application
        @param expected the options, the method, the address, and the body of the request
        @param organization the organization of the request, an empty string for none; only for the Zoho applications
    */
    private checkRequest(string app, list<auto> expected, *string organization = "o2") {
        assertEq(1, handler.requests.size(), "one request");
        hash<auto> request = handler.requests[0];
        assertEq(expected[1], request.method, "method");
        (string path, *string query) = request.path.split("?");
        assertEq(expected[2], path, "address");
        assertEq(app == "FreshBooks" || !(expected[4] || organization)
            ? NOTHING
            : (expected[4] ?? "") + (expected[4] && organization ? "&" : "")
                + (organization ? "organization_id=" + encode_url(organization, True) : ""),
            query, "account");
        # Zoho Invoice has the organization of the request as a header, too
        assertEq(app == "ZohoInvoice" ? organization : NOTHING, request.organization, "account in the headers");
        assertEq(expected[3], request.body, "body");
    }

    #! A request without one of the required values, or with a value of a wrong type, is refused
    private refusedTest(string app, string name) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        hash<auto> options = getOptions(app, action, getExpected(app, name)[0]);
        foreach string option in (keys getExpected(app, name)[0]) {
            if (action.options{option}.required) {
                refused(prov, options + {option: NOTHING}, option + " without a value");
                refused(prov, options - option, "no " + option);
                refused(prov, options + {option: ""}, "an empty string as " + option);
            }
            # a part of a request, such as an address or a line item, can have other fields of the API, too
            int code = action.options{option}.type.getBaseTypeCode();
            refused(prov, options + {option: (code == NT_HASH || code == NT_LIST) && option !~ /_ids$/
                    ? "a"
                    : {"a": 1}},
                "a value of another type as " + option);
        }
        if (name == "email-invoice") {
            refused(prov, options + {"to_mail_ids": ()}, "no recipients");
            refused(prov, options + {"to_mail_ids": ("",)}, "only an empty recipient");
        }
    }

    #! Returns the expected request with another ID in the address
    private static list<auto> replaceId(list<auto> expected, string old, string id) {
        expected[2] = (map $1 == old ? id : $1, expected[2].split("/")).join("/");
        if (expected[4]) {
            expected[4] = (map $1 =~ /=/ && $1.split("=")[1] == old ? $1.split("=")[0] + "=" + id : $1,
                expected[4].split("&")).join("&");
        }
        return expected;
    }

    #! Returns what is expected without the given argument in the address
    private static list<auto> withoutArg(list<auto> expected, string name) {
        expected[4] = (foldl $1 + "&" + $2, (select expected[4].split("&"), $1.split("=")[0] != name)) ?? "";
        return expected;
    }

    #! An ID is sent URL-encoded, without whitespace around it; a value that is no ID is refused
    private idTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        hash<string, bool> optional = map {$1.key: True}, action.options.pairIterator(), !$1.value.required;
        foreach AbstractDataProvider prov in (getActionProviders(app, name)) {
            checkIds(app, name, prov, options, expected, optional);
            if (options.package_ids) {
                checkPackageIds(app, prov, options, expected, optional);
            }
        }
    }

    #! Checks the IDs of the packages of a shipment order: the address has them as a list
    private checkPackageIds(string app, AbstractDataProvider prov, hash<auto> options, list<auto> expected,
            hash<string, bool> optional) {
        string old = options.package_ids.join(",");
        foreach hash<auto> i in ((
            {"given": ("pi7",), "sent": "pi7"},
            {"given": "pi7", "sent": "pi7"},
            {"given": (" pi7\n", 460000000026049), "sent": "pi7,460000000026049"},
            {"given": ("pi7", SpecialId), "sent": "pi7," + encode_url(SpecialId, True)},
        )) {
            sent(app, prov, options + {"package_ids": i.given}, replaceId(expected, old, i.sent),
                sprintf("package_ids: %y", i.given));
        }
        foreach auto value in ((NOTHING, "", " ", (), ("",))) {
            if (optional.package_ids) {
                sent(app, prov, options + {"package_ids": value}, withoutArg(expected, "package_ids"),
                    sprintf("package_ids: %y", value));
            } else {
                refused(prov, options + {"package_ids": value}, sprintf("package_ids: %y", value), "package_ids");
            }
        }
        foreach auto value in ((("pi7", ""), ("pi7", " "), ("pi7", NOTHING), ("pi7", ".."), ("pi7", {"a": 1}))) {
            refused(prov, options + {"package_ids": value}, sprintf("package_ids: %y", value), "package_ids");
        }
    }

    #! Checks the IDs in the requests of a data provider
    private checkIds(string app, string name, AbstractDataProvider prov, hash<auto> options, list<auto> expected,
            hash<string, bool> optional) {
        foreach string option in (keys options) {
            string what = option + ": ";
            if (option == "status") {
                # one of the allowed values
                refused(prov, options + {option: options.status + "\n"}, what + "with a line end");
                refused(prov, options + {option: options.status + "/x"}, what + "with a slash");
                continue;
            }
            if (option !~ /(^|_)id$/) {
                continue;
            }
            if (option == "id") {
                # an integer in the API
                list<auto> number = replaceId(expected, "7", "567114");
                foreach auto value in ((567114, "567114", " 567114\n")) {
                    sent(app, prov, options + {option: value}, number, sprintf("%s%y", what, value));
                }
                foreach auto value in (("567114abc", "7.5", "1e3", "-7", "0x10", "7 8", " ", "0", "7/8", ".",
                    "9999999999999999999", 7.5, 0, -7)) {
                    refused(prov, options + {option: value}, sprintf("%s%y", what, value));
                }
                continue;
            }
            string id = options{option};
            if (expected[3]{option}) {
                # an ID in the body
                sent(app, prov, options + {option: " " + id + "\n"}, expected, what + "whitespace around it");
                expected[3]{option} = "460000000026049";
                sent(app, prov, options + {option: 460000000026049}, expected, what + "a number");
                expected[3]{option} = id;
                continue;
            }
            sent(app, prov, options + {option: " " + id + "\n"}, expected, what + "whitespace around it");
            if (app != "FreshBooks") {
                # an ID that another step has read as a number
                sent(app, prov, options + {option: 460000000026049}, replaceId(expected, id, "460000000026049"),
                    what + "a number", option == "organization_id" ? "460000000026049" : "o2");
            }
            sent(app, prov, options + {option: SpecialId},
                replaceId(expected, id, encode_url(SpecialId, True)), what + SpecialId,
                option == "organization_id" ? SpecialId : "o2");
            foreach string value in ((".", "..", " .. ", "/", "?")) {
                if (option == "organization_id" && isFormerAction(app, name)) {
                    sent(app, prov, options + {option: value}, expected, sprintf("%s%y", what, value), trim(value));
                    continue;
                }
                refused(prov, options + {option: value}, sprintf("%s%y", what, value), option);
            }
            if (option != "organization_id") {
                foreach auto value in ((" ", "\t\r\n", "", NOTHING)) {
                    if (optional{option}) {
                        sent(app, prov, options + {option: value}, withoutArg(expected, option),
                            sprintf("%s%y", what, value));
                    } else {
                        refused(prov, options + {option: value}, sprintf("%s%y", what, value), option);
                    }
                }
            }
        }
    }

    #! The account is the one of the request; without it nothing is sent
    /** The Zoho applications use the organization of the REST client if the request has none; the actions of FreshBooks
        delete a record, so they do not use the account of the REST client instead of an empty one

        The actions of Zoho Inventory that could send their requests in version 1.5 send them without an organization,
        too, if neither the request nor the REST client has one
    */
    private accountTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        string option = (select ("organization_id", "account_id", "business_id"), action.options{$1})[0];
        assertTrue(action.options{option}.required, option + " is required in the form");

        foreach AbstractDataProvider prov in (getActionProviders(app, name, False)) {
            sent(app, prov, options, expected, "the account of the request, none in the client");
            if (isFormerAction(app, name)) {
                sent(app, prov, options - option, expected, "no account", "");
                map sent(app, prov, options + {option: $1}, expected, sprintf("no account, %y", $1), ""),
                    (NOTHING, NULL, "", " ", "\t\r\n");
                continue;
            }
            refused(prov, options - option, "no account", option);
            foreach auto value in ((NOTHING, "", " ", "\t\r\n")) {
                refused(prov, options + {option: value}, sprintf("no account, %y", value), option);
            }
        }

        foreach AbstractDataProvider prov in (getActionProviders(app, name)) {
            if (app != "FreshBooks") {
                sent(app, prov, options - option, expected, "the organization of the client", "o1");
                sent(app, prov, options + {option: " "}, expected, "the organization of the client instead of a blank",
                    "o1");
            } else {
                refused(prov, options - option, "no account, one in the client", option);
                foreach auto value in ((NOTHING, NULL, "", " ", "\t", "\t\r\n")) {
                    refused(prov, options + {option: value}, sprintf("no account, %y, one in the client", value),
                        option);
                }
            }
        }
    }

    #! An option without a value is left out of the request, also if it has an empty value; a required one is refused
    /** The updates that could send their requests in version 1.5 send an empty text, date, and list as before; see
        @ref getSentEmptyValue()
    */
    private emptyTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        *hash<string, AbstractDataField> request_fields = prov.getRequestType().getFields();
        foreach string option in (keys expected[3]) {
            list<auto> without = expected;
            remove without[3]{option};
            if (option =~ /^(estimate|invoice|purchaseorder|salesorder)_number$/) {
                remove without[4];
            }
            int code = action.options{option}.type.getBaseTypeCode();
            foreach auto value in ((NOTHING, NULL, "", " ", "\t\r\n") + (code == NT_LIST || code == NT_HASH
                    ? ((), {}, ({},), {"name": "", "phone": NOTHING})
                    : ())) {
                string what = sprintf("%s: %y", option, value);
                if (action.options{option}.required) {
                    refused(prov, options + {option: value}, what, option);
                } else if (*hash<auto> empty = getSentEmptyValue(app, name, request_fields{option}, value)) {
                    list<auto> with_empty = without;
                    with_empty[3]{option} = empty.sent;
                    if (option =~ /_number$/ && empty.sent.val() && expected[4]) {
                        with_empty[4] = expected[4];
                    }
                    sent(app, prov, options + {option: value}, with_empty, what);
                } else {
                    sent(app, prov, options + {option: value}, without, what);
                }
            }
            if (code == NT_LIST && expected[3]{option}[0].typeCode() == NT_HASH) {
                # an empty line beside a filled one is not sent
                foreach auto value in (({}, {"name": "", "phone": NOTHING}, {"name": " ", "line": {"number": NULL}})) {
                    list<auto> filled = expected[3]{option};
                    map sent(app, prov, options + {option: $1}, expected, sprintf("%s with an empty line: %y",
                        option, $1)), (filled + (value,), (value,) + filled, (value,) + filled + (value, value));
                }
            }
        }
        # only the options that the form requires
        hash<auto> required = map {$1.key: $1.value}, options.pairIterator(), action.options{$1.key}.required;
        expected[3] = map {$1.key: $1.value}, expected[3].pairIterator(), action.options{$1.key}.required;
        if (expected[4] =~ /^ignore_auto_number_generation/) {
            remove expected[4];
        }
        foreach string option in (keys (options - keys required)) {
            if (expected[4]) {
                expected = withoutArg(expected, option);
            }
        }
        sent(app, prov, required, expected, "only the required options");
    }

    #! Dates, numbers, percentages, and the elements of lists are sent as the API takes them
    private valuesTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        foreach string option in (keys expected[3]) {
            if (option =~ /(^|_)date$/) {
                assertRegex("YYYY-MM-DD", (action.options{option}.desc + action.options{option}.example_value).upr(),
                    option + ": the form names the format");
                checkDates(app, prov, options, expected, option);
            } else if (option == "discount") {
                checkSent(app, prov, options, expected, option, {"10%": "10%", "2.5 %": "2.5%"});
                # an amount is a number, but a text for a sales order
                bool text = name =~ /salesorder$/;
                checkSent(app, prov, options, expected, option, {"7.25": text ? "7.25" : 7.25});
                list<auto> number = expected;
                number[3].discount = text ? "5" : 5;
                sent(app, prov, options + {"discount": 5}, number, "a number as the discount");
                map refused(prov, options + {option: $1}, sprintf("%s %y", option, $1), option),
                    ("abc", "%", "10%%", "1,5", "-1", "-1%", -1, -0.5);
            } else if (action.options{option}.type.getBaseTypeCode() == NT_FLOAT) {
                checkSent(app, prov, options, expected, option, {"7.25": 7.25, "0": 0, "3": 3});
                map refused(prov, options + {option: $1}, sprintf("%s %y", option, $1), option),
                    ("abc", "1,5", "5 EUR");
            } else if (action.options{option}.type.getBaseTypeCode() == NT_INT) {
                checkSent(app, prov, options, expected, option, {"30": 30, "0": 0});
                map refused(prov, options + {option: $1}, sprintf("%s %y", option, $1), option), ("abc", "30 days");
            } else if (*list<auto> allowed = action.options{option}.allowed_values) {
                map checkSent(app, prov, options, expected, option, {$1.value: $1.value}), allowed;
            } else if (action.options{option}.type.getBaseTypeCode() == NT_LIST) {
                checkElements(app, name, prov, options, expected, option);
            }
        }
    }

    #! A value of 0 is a value: it is sent, and it is what takes a discount away in an update
    /** The text \c "0" is @ref False in Qore, like the empty text, which is not sent
    */
    private zeroTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        hash<string, AbstractDataField> request_fields = prov.getRequestType().getFields();
        foreach string option in (keys expected[3]) {
            foreach hash<auto> i in (getZeros(request_fields{option}, name =~ /salesorder$/)) {
                list<auto> zero = expected;
                zero[3]{option} = i.sent;
                sent(app, prov, options + {option: i.value}, zero, sprintf("%s: %y", option, i.value));
            }
            if (option =~ /(^|_)date$/) {
                map refused(prov, options + {option: $1}, sprintf("%s: %y", option, $1), option), ("0", 0, 0.0);
            }
            if (expected[3]{option}.typeCode() != NT_LIST || expected[3]{option}[0].typeCode() != NT_HASH) {
                continue;
            }
            hash<string, AbstractDataField> fields = request_fields{option}.getType().getElementType().getFields();
            foreach string field in (keys expected[3]{option}[0]) {
                foreach hash<auto> i in (getZeros(fields{field}, name =~ /(salesorder|recurring-invoice)$/)) {
                    list<auto> zero = expected;
                    zero[3]{option}[0]{field} = i.sent;
                    hash<auto> given = options;
                    given{option}[0]{field} = i.value;
                    sent(app, prov, given, zero, sprintf("%s: %s: %y", option, field, i.value));
                }
            }
        }
    }

    #! Returns the forms of the value 0 for a field, with what is sent for each
    /** @param field the field
        @param discount_as_text if the API takes the amount of a discount as text

        @return a hash for each form with the keys \c value and \c sent
    */
    private static list<hash<auto>> getZeros(AbstractDataField field, bool discount_as_text) {
        if (field.getName() == "discount") {
            return map ("value": $1[0], "sent": discount_as_text ? $1[1] : $1[2]), (
                (0, "0", 0), (0.0, "0", 0), ("0", "0", 0), (" 0\n", "0", 0), ("0.0", "0.0", 0), ("0%", "0%", "0%"),
                ("0 %", "0%", "0%"), ("0.00%", "0.00%", "0.00%"),
            );
        }
        switch (field.getType().getBaseTypeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return map ("value": $1, "sent": 0), (0, 0.0, "0", "0.0");
            case NT_BOOLEAN:
                return ({"value": False, "sent": False},);
            case NT_STRING:
                return field.getName() =~ /(^|_)date$/ || field.getAllowedValues()
                    ? ()
                    : ({"value": "0", "sent": "0"},);
        }
        return ();
    }

    #! A large or a small number is sent with all its digits, also where the API takes a text
    private digitsTest(string app, string name) {
        list<auto> expected = getExpected(app, name);
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        hash<string, AbstractDataField> request_fields = prov.getRequestType().getFields();
        foreach string option in (keys expected[3]) {
            foreach hash<auto> i in (getNumbers(request_fields{option}, name =~ /salesorder$/)) {
                list<auto> number = expected;
                number[3]{option} = i.sent;
                sent(app, prov, options + {option: i.value}, number, sprintf("%s: %y", option, i.value));
            }
            if (expected[3]{option}.typeCode() != NT_LIST || expected[3]{option}[0].typeCode() != NT_HASH) {
                continue;
            }
            hash<string, AbstractDataField> fields = request_fields{option}.getType().getElementType().getFields();
            foreach string field in (keys expected[3]{option}[0]) {
                foreach hash<auto> i in (getNumbers(fields{field}, name =~ /(salesorder|recurring-invoice)$/)) {
                    list<auto> number = expected;
                    number[3]{option}[0]{field} = i.sent;
                    hash<auto> given = options;
                    given{option}[0]{field} = i.value;
                    sent(app, prov, given, number, sprintf("%s: %s: %y", option, field, i.value));
                }
            }
        }
    }

    #! Returns numbers with many digits for a field, with what is sent for each
    /** @param field the field
        @param discount_as_text if the API takes the amount of a discount as text

        @return a hash for each number with the keys \c value and \c sent
    */
    private static list<hash<auto>> getNumbers(AbstractDataField field, bool discount_as_text) {
        string name = field.getName();
        # the number, the same as a text, and what a number field sends
        list<auto> numbers = (
            (123456789012.12, "123456789012.12", 123456789012.12),
            (123456789012.12n, "123456789012.12", 123456789012.12),
            ("123456789012.12", "123456789012.12", 123456789012.12),
            (9999999999999.99, "9999999999999.99", 9999999999999.99),
            (1234567890, "1234567890", 1234567890),
            (1500000000.0, "1500000000", 1500000000),
            (0.00001, "0.00001", 0.00001),
            (0.07, "0.07", 0.07),
            (0.1 + 0.2, "0.3", 0.1 + 0.2),
        );
        if (name == "discount" || name =~ /^(rate|budget_hours|budget_amount)$/ || field.getType()
                .getBaseTypeCode() == NT_FLOAT) {
            bool as_text = name == "discount" ? discount_as_text : field.getType().getBaseTypeCode() == NT_STRING;
            return map ("value": $1[0], "sent": as_text ? $1[1] : $1[2]), numbers;
        }
        return ();
    }

    #! An action that makes a request has the type of its answer, so that a mapping can take the values from it
    private outputTypeTest(string app) {
        int count = 0;
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app)) {
            if (action.action_code != DPAT_API) {
                continue;
            }
            *AbstractDataProviderType type = action.output_type
                ?? (action.get_output_type ? action.get_output_type() : NOTHING);
            assertTrue(exists type, action.action + ": the action has an output type");
            assertGt(0, type.getFields().size(), action.action + ": the output type has fields");
            AbstractDataProviderType answer = getProvider(app, action).getResponseType();
            assertEq(keys answer.getFields(), keys type.getFields(), action.action + ": the fields of the answer");
            ++count;
        }
        assertGt(20, count, "premise: the application has actions that make a request");
    }

    #! Checks what is sent for the given texts
    private checkSent(string app, AbstractDataProvider prov, hash<auto> options, list<auto> expected, string option,
            hash<auto> values) {
        foreach hash<auto> i in (values.pairIterator()) {
            expected[3]{option} = i.value;
            sent(app, prov, options + {option: i.key}, expected, sprintf("%s: %y", option, i.key));
        }
    }

    #! A date is sent as YYYY-MM-DD: a text or a date with a time gives the date in its own time zone
    private checkDates(string app, AbstractDataProvider prov, hash<auto> options, list<auto> expected, string option) {
        expected[3]{option} = "2026-12-26";
        TimeZone tz = TimeZone::get();
        on_exit set_thread_tz(tz);
        foreach string zone in (("Asia/Tokyo", "America/Los_Angeles")) {
            set_thread_tz(new TimeZone(zone));
            foreach auto value in (("2026-12-26", " 2026-12-26\n", "20261226", "2026-12-26T23:30:00-08:00", 2026-12-26,
                    2026-12-26T00:30:00+09:00, 2026-12-26T23:30:00Z)) {
                sent(app, prov, options + {option: value}, expected, sprintf("%s: %s: %y", zone, option, value));
            }
            # a number is no date: it would be taken as seconds; 1798243200 are the seconds of 2026-12-26
            foreach auto value in (("26.12.2026", "2026-02-30", "tomorrow", 20261226, 0, 1798243200, 1798243200.0,
                    "1999-12-31", "2101-01-01", 1D)) {
                refused(prov, options + {option: value}, sprintf("%s: %s: %y", zone, option, value), option);
            }
        }
    }

    #! The elements of a list have their own required fields, and can have other fields of the API
    private checkElements(string app, string name, AbstractDataProvider prov, hash<auto> options,
            list<auto> expected, string option) {
        hash<auto> element = expected[3]{option}[0];
        expected[3]{option} = (element + {"other_field": "a"},);
        sent(app, prov, options + {option: expected[3]{option}}, expected, option + ": another field");
        sent(app, prov, options + {option: expected[3]{option}[0]}, expected, option + ": one element, not in a list");
        hash<string, AbstractDataField> fields = prov.getRequestType().getFields(){option}.getType().getElementType()
            .getFields();
        assertEq((), (select keys element, !fields{$1}), option + ": the form shows the fields");
        foreach string field in (keys element) {
            hash<auto> other = expected[3]{option}[0];
            remove other{field};
            foreach auto value in ((NOTHING, "", " ")) {
                string what = sprintf("%s: %s %y", option, field, value);
                if (fields{field}.isMandatory()) {
                    refused(prov, options + {option: (element + {field: value},)}, what, field);
                } else {
                    list<auto> without = expected;
                    *hash<auto> empty = getSentEmptyValue(app, name, fields{field}, value);
                    without[3]{option} = (other + (empty ? {field: empty.sent} : NOTHING),);
                    sent(app, prov, options + {option: (expected[3]{option}[0] + {field: value},)}, without, what);
                }
            }
        }
    }

    #! A request refuses other fields; its parts accept them, but no value of another type in a field that they have
    /** A part is a line item, an address, a contact person, a custom field, or an invoice of a payment
    */
    private partsTest(string app, string name) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx(app, name);
        AbstractDataProvider prov = providers{app}.getChildProviderEx(name);
        list<auto> expected = getExpected(app, name);
        hash<auto> options = getOptions(app, action, expected[0]);
        hash<string, AbstractDataField> fields = prov.getRequestType().getFields();
        foreach auto value in (("a", 1, {"a": 1})) {
            refused(prov, options + {"other_field": value}, sprintf("another field of the request: %y", value),
                "other_field");
        }

        foreach string option in (keys expected[3]) {
            bool in_list = expected[3]{option}.typeCode() == NT_LIST && expected[3]{option}[0].typeCode() == NT_HASH;
            if (!in_list && expected[3]{option}.typeCode() != NT_HASH) {
                assertEq(-1, (action.options{option}.desc ?? "").find(PartText), option + ": no part");
                continue;
            }
            assertNeq(-1, (action.options{option}.desc ?? "").find(PartText), option + ": the form says it");
            AbstractDataProviderType type = fields{option}.getType();
            hash<string, AbstractDataField> part_fields = (in_list ? type.getElementType() : type).getFields();
            hash<auto> part = in_list ? expected[3]{option}[0] : expected[3]{option};
            assertGt(0, part.size(), option + ": has fields");

            # other fields are sent as they are
            foreach auto value in (("a", 1, True, 0, False, {"a": ({"b": 1},)}, ("a", "b"))) {
                hash<auto> other = part + {"other_field": value};
                auto sent_value = in_list ? (other,) : other;
                list<auto> with_other = expected;
                with_other[3]{option} = sent_value;
                sent(app, prov, options + {option: sent_value}, with_other, sprintf("%s: another field: %y", option,
                    value));
            }

            # the fields that the part has are checked
            foreach string field in (keys part) {
                assertTrue(exists part_fields{field}, sprintf("%s: the part has %s", option, field));
                foreach auto value in (({"a": 1}, ({"a": 1}, {"a": 2}))) {
                    hash<auto> wrong = part + {field: value};
                    refused(prov, options + {option: in_list ? (wrong,) : wrong},
                        sprintf("%s: %s: %y", option, field, value), field);
                }
            }
        }
    }

    #! Zoho Inventory answers with a record or with a list that has the record as its only element
    /** The documentation of a shipment order has the key "shipment_order" for a new one, and "shipmentorder" for an
        update.  The other actions return what the answer has, as before; see @ref savedActionTest()
    */
    private inventoryAnswerTest() {
        on_exit remove handler.answer;
        foreach list<auto> i in ((
            ("create-package", "package", {"package_id": "k7"}),
            ("update-package", "package", {"package_id": "k7"}),
            ("update-contact-person", "contact_person", {"contact_person_id": "p7"}),
            ("create-item", "item", {"item_id": "i7"}),
            ("create-invoice", "invoice", {"invoice_id": "v7"}),
            ("create-shipment-order", "shipment_order", {"shipment_id": "h7"}),
            ("update-shipment-order", "shipmentorder", {"shipment_id": "h7"}),
        )) {
            hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory", i[0]);
            hash<auto> options = getOptions("ZohoInventory", action, getExpected("ZohoInventory", i[0])[0]);
            AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx(i[0]);
            foreach auto record in ((i[2], (i[2],))) {
                handler.answer = {"code": 0, "message": "done", i[1]: record};
                assertEq(i[2], request(prov, options), sprintf("%s: %y", i[0], record));
            }
            foreach hash<auto> none in (({}, {i[1]: ()}, {i[1]: NOTHING})) {
                handler.answer = {"code": 0, "message": "done"} + none;
                assertNothing(request(prov, options), sprintf("%s: no record: %y", i[0], none));
            }
        }
    }

    #! The documentation has the fields of an item group beside the code and the message of the answer
    private itemGroupAnswerTest() {
        on_exit remove handler.answer;
        hash<auto> group = {"group_id": "g7", "group_name": "Bags", "items": ({"item_id": "i7", "name": "Small"},)};
        foreach string name in (("create-item-group", "update-item-group", "get-item-group")) {
            hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory", name);
            hash<auto> options = getOptions("ZohoInventory", action, getExpected("ZohoInventory", name)[0]);
            AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx(name);
            handler.answer = {"code": 0, "message": "done"} + group;
            assertEq(group, request(prov, options), name + ": the item group");
            handler.answer = {"code": 0, "message": "done", "item_group": group};
            assertEq(group, request(prov, options), name + ": the item group under a name");
            handler.answer = {"code": 0, "message": "done", "item_group": (group,)};
            assertEq((group,), request(prov, options), name + ": a list with the item group");
            handler.answer = {"code": 0, "message": "done"};
            assertNothing(request(prov, options), name + ": no item group");
        }
    }

    #! The next step reads the answer of a saved action with the same path as before: a list is returned as a list
    private packageAnswerTest() {
        on_exit remove handler.answer;
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory",
            "get-package");
        hash<auto> options = getOptions("ZohoInventory", action, getExpected("ZohoInventory", "get-package")[0]);
        hash<auto> record = {"package_id": "k7", "package_number": "P-7"};
        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx("get-package");
        foreach auto value in ((record, (record,))) {
            handler.answer = {"code": 0, "message": "done", "package": value};
            assertEq(value, request(prov, options), sprintf("%y", value));
        }
        handler.answer = {"code": 0, "message": "done"};
        assertNothing(request(prov, options), "no package");
    }

    #! The documentation has the packages of a search under the name "package"
    private packageListTest() {
        on_exit remove handler.answer;
        list<auto> packages = ({"package_id": "k7", "package_number": "P-7"}, {"package_id": "k8"});
        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx("packages");
        foreach string name in (("package", "packages")) {
            handler.requests = ();
            handler.answer = {"code": 0, "message": "done", name: packages};
            assertEq(packages, map $1, prov.searchRecords(NOTHING, {"organization_id": "o2"}), name + ": the packages");
            assertEq(1, handler.requests.size(), name + ": one request");
            assertEq("inventory/v1/packages?organization_id=o2", handler.requests[0].path, name + ": the address");
            handler.answer = {"code": 0, "message": "done", name: ()};
            assertEq((), map $1, prov.searchRecords(NOTHING, {"organization_id": "o2"}), name + ": no packages");
        }
        handler.answer = {"code": 0, "message": "done"};
        assertEq((), map $1, prov.searchRecords(NOTHING, {"organization_id": "o2"}), "an answer without packages");
    }

    #! The form has the fields that the documentation of the API names for an item; a saved action can have others
    private updateItemGroupItemTest() {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory",
            "update-item-group");
        assertEq(("name", "purchase_rate", "rate", "sku"),
            sort(keys action.options.items.type.getElementType().getFields()), "the fields of an item");

        list<auto> expected = getExpected("ZohoInventory", "update-item-group");
        list<auto> items = (
            {"item_id": "ii7", "name": "Name A", "attribute_option_name1": "Small", "reorder_level": 2},
            {"item_id": "ii8", "sku": "SKU B", "initial_stock": 0, "initial_stock_rate": 1.5},
        );
        expected[3].items = items;
        sent("ZohoInventory", providers.ZohoInventory.getChildProviderEx("update-item-group"),
            getOptions("ZohoInventory", action, expected[0] + {"items": items}), expected, "items with other fields");
    }

    #! An inventory adjustment of each type is sent with all its fields, also one that lowers a quantity or a value
    /** The documentation of the API has \c quantity_adjusted only for the type \c quantity, and it does not say how a
        line item gives the new value for the type \c value
    */
    private adjustmentTest() {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory",
            "create-item-adjustment");
        assertEq(("adjustment_account_id", "description", "item_id", "item_total", "name", "quantity_adjusted", "unit"),
            sort(keys action.options.line_items.type.getElementType().getFields()), "the fields of a line item");

        hash<auto> item = {"item_id": "ii7", "name": "Name A", "description": "Description A", "unit": "Unit A",
            "adjustment_account_id": "aai7"};
        foreach auto value in ((12.5, -12.5, -3, "-12.5")) {
            adjustmentTestIntern(action, "quantity", item + {"quantity_adjusted": value}, "quantity_adjusted");
            adjustmentTestIntern(action, "quantity", item + {"quantity_adjusted": -1.5, "item_total": value},
                "item_total");
            adjustmentTestIntern(action, "value", item + {"item_total": value}, "item_total");
            # a field that the form does not have is sent as it is, so that a saved action that has it goes on
            adjustmentTestIntern(action, "value", item + {"value_adjusted": value});
        }
    }

    #! Checks the whole request of an inventory adjustment with one line item
    /** @param action the action
        @param type the type of the adjustment
        @param item the line item
        @param number the name of the field whose value is sent as a number, also if it is given as a text
    */
    private adjustmentTestIntern(hash<DataProviderActionInfo> action, string type, hash<auto> item, *string number) {
        list<auto> expected = getExpected("ZohoInventory", "create-item-adjustment");
        hash<auto> options = getOptions("ZohoInventory", action,
            expected[0] + {"adjustment_type": type, "line_items": (item,)});
        hash<auto> sent_item = item + (number && item{number}.typeCode() == NT_STRING
            ? {number: item{number}.toFloat()}
            : NOTHING);
        expected[3] += {"adjustment_type": type, "line_items": (sent_item,)};
        sent("ZohoInventory", providers.ZohoInventory.getChildProviderEx("create-item-adjustment"), options, expected,
            sprintf("%s: %y", type, item));
    }

    #! An update of Zoho Inventory needs only the ID of the record; each other field can be given alone
    private oneFieldTest(string name) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory", name);
        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx(name);
        hash<string, AbstractDataField> fields = prov.getRequestType().getFields();
        list<auto> all = getExpected("ZohoInventory", name);
        # the shipment order has other options in the address, too
        string id_name = WriteActions.ZohoInventory{name}[3].typeCode() == NT_LIST
            ? WriteActions.ZohoInventory{name}[3][0]
            : WriteActions.ZohoInventory{name}[3];
        assertEq(sort(("organization_id", id_name)),
            sort(map $1.key, action.options.pairIterator(), $1.value.required), "the form");
        assertEq((id_name,), (map $1.key, fields.pairIterator(), $1.value.isMandatory()
            && $1.key != "organization_id"), "the request type");

        hash<auto> id = all[0]{id_name,};
        # the ID alone, and with values that are empty
        foreach hash<auto> none in (({}, map {$1: ""}, keys (all[0] - id_name))) {
            *hash<auto> empty = map {$1.key: ""}, none.pairIterator(),
                getSentEmptyValue("ZohoInventory", name, fields{$1.key}, $1.value);
            assertEq(isFormerUpdate("ZohoInventory", name) && none, empty.val(), "an empty text is sent");
            sent("ZohoInventory", prov, getOptions("ZohoInventory", action, id) + none, (id, all[1], all[2],
                empty ?? {}, ""), sprintf("ID and %y", none));
        }
        hash<string, string> args = {
            "package_ids": "package_ids=pi7,pi8",
            "salesorder_id": "salesorder_id=si7",
        };
        int count = 0;
        foreach hash<auto> i in ((all[0] - id_name).pairIterator()) {
            hash<auto> values = id + {i.key: i.value};
            *string arg = name == "update-shipment-order" ? args{i.key} : NOTHING;
            sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values), (values, all[1], all[2],
                arg ? {} : {i.key: i.value},
                arg ?? (i.key =~ /^(salesorder|purchaseorder)_number$/ ? "ignore_auto_number_generation=true" : "")),
                "ID and " + i.key);
            ++count;
        }
        assertEq(action.options.size() - 2, count, "each field was given alone");
    }

    #! A saved action sends what it sent before: its options are all there, and no other one is required
    private formerOptionsTest(string name) {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory", name);
        hash<auto> former = FormerInventoryOptions{name};
        assertEq((), (select former.required + former.optional, !action.options{$1}), "the options are in the form");
        assertEq(sort(former.required), sort(map $1.key, action.options.pairIterator(),
            $1.value.required && $1.key != "organization_id"), "the required options");

        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx(name);
        list<auto> expected = getExpected("ZohoInventory", name);
        *string id = WriteActions.ZohoInventory{name}[3];
        foreach list<string> names in ((former.required, former.required + former.optional)) {
            hash<auto> values = expected[0]{names};
            if (values.discount) {
                # the option was a number
                values.discount = 5.5;
            }
            hash<auto> body = id ? values - id : values;
            sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values), (values, expected[1],
                expected[2], body, values.salesorder_number || values.purchaseorder_number ? expected[4] : NOTHING),
                sprintf("%d options", names.size()));
        }
    }

    #! An action that was saved with version 1.5 sends what it sent, and returns what it returned
    /** Each check here has the same result with that version
    */
    private savedActionTest(string name) {
        on_exit remove handler.answer;
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory", name);
        hash<auto> former = FormerInventoryOptions{name};
        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx(name);
        list<auto> all = getExpected("ZohoInventory", name);
        *string id = WriteActions.ZohoInventory{name}[3];

        # the values that are saved are values of the option, which an editor checks
        foreach string option in (former.required + former.optional) {
            foreach auto value in ({
                "int": (0, 30),
                "float": (0, 5, 0.0, 5.5),
                "list": (({"item_id": "ii7", "rate": 5.5, "quantity": 2},),),
            }{former.types{option} ?? ""} ?? ("a", "7")) {
                if (action.options{option}.allowed_values || option =~ /(^|_)date$/) {
                    value = all[0]{option};
                }
                try {
                    action.options{option}.type.acceptsValue(value);
                } catch (hash<ExceptionInfo> ex) {
                    fail(sprintf("%s: %y: %s: %s", option, value, ex.err, ex.desc));
                }
            }
        }

        # all options; the argument for a number in the address is new
        hash<auto> values = all[0]{former.required + former.optional};
        remove values.purchaseorder_number;
        remove values.salesorder_number;
        if (exists values.discount) {
            values.discount = 5.5;
        }
        hash<auto> body = id ? values - id : values;
        list<auto> expected = (values, all[1], all[2], body, NOTHING);
        hash<auto> options = getOptions("ZohoInventory", action, values);
        sent("ZohoInventory", prov, options, expected, "all options");

        # no organization in the action and none in the REST client
        sent("ZohoInventory", no_account_providers.ZohoInventory.getChildProviderEx(name), values, expected,
            "no organization", "");
        sent("ZohoInventory", no_account_providers.ZohoInventory.getChildProviderEx(name),
            values + {"organization_id": ""}, expected, "an empty organization", "");

        # fields that a request can have and that the form does not have
        if (*hash<auto> more = FormerInventoryRequestFields{name}) {
            assertEq((), (select keys more, action.options{$1}), "the form does not have them");
            expected[3] = body + more;
            sent("ZohoInventory", prov, options + more, expected, sprintf("%y", keys more));
        }

        if (name =~ /^update-/) {
            # each option that is emptied, and all of them
            hash<auto> emptied = map {$1: former.types{$1} == "list" ? () : ""}, former.optional,
                (!former.types{$1} || former.types{$1} == "list") && !action.options{$1}.allowed_values;
            emptied += map {$1: ""}, keys FormerInventoryRequestFields{name};
            assertGt(3, emptied.size(), "options that can be emptied");
            # a date that is emptied can clear the date of the record
            assertEq(EmptiedDates{name} ?? (), sort(map $1, keys emptied, $1 =~ /(^|_)date$/), "dates");
            foreach hash<auto> i in (emptied.pairIterator()) {
                expected[3] = body + {i.key: i.value};
                sent("ZohoInventory", prov, options + {i.key: i.value}, expected, sprintf("%s: %y", i.key, i.value));
                expected[3] = {i.key: i.value};
                sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values{id,} + {i.key: i.value}),
                    expected, sprintf("only %s: %y", i.key, i.value));
            }
            expected[3] = emptied;
            sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values{id,} + emptied), expected,
                "all of them");
            # a text in a line
            if (*string list_name = (select keys former.types, former.types{$1} == "list")[0]) {
                hash<auto> line = {"line_item_id": "l7", "name": "", "description": "", "tax_id": ""};
                if (list_name == "items") {
                    line = {"item_id": "ii7", "name": "", "sku": ""};
                }
                expected[3] = {list_name: (line,)};
                sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values{id,}
                    + {list_name: (line,)}), expected, "empty texts in a line");
            }
        }
        if (name == "update-contact") {
            foreach string address in (("billing_address", "shipping_address")) {
                foreach hash<auto> value in (({}, {"city": "", "zip": ""}, {"city": "Rome", "street2": ""})) {
                    expected[3] = {address: value};
                    sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values{id,} + {address: value}),
                        expected, sprintf("%s: %y", address, value));
                }
            }
        }

        # the next step reads the answer with the same path, for a list, too
        (string record_name, string id_name) = FormerInventoryAnswers{name};
        hash<auto> record = {id_name: "r7", "name": "Ada"};
        handler.answer = {"code": 0, "message": "done", record_name: record};
        assertEq(record, request(prov, options), "a record");
        handler.answer{record_name} = (record,);
        auto rv = request(prov, options);
        assertEq((record,), rv, "a list with the record");
        assertEq("r7", rv[0]{id_name}, "the ID in the list");
        remove handler.answer{record_name};
        assertNothing(request(prov, options), "no record");
    }

    #! What the documentation requires is sent as documented if it is given
    private shipmentDocumentedFieldsTest() {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInventory",
            "update-shipment-order");
        AbstractDataProvider prov = providers.ZohoInventory.getChildProviderEx("update-shipment-order");
        list<auto> all = getExpected("ZohoInventory", "update-shipment-order");
        hash<auto> values = all[0]{"shipment_id", "shipment_number", "date", "delivery_method", "salesorder_id",
            "package_ids"};
        assertEq(6, values.size());
        sent("ZohoInventory", prov, getOptions("ZohoInventory", action, values), (values, all[1], all[2],
            values{"shipment_number", "date", "delivery_method"}, all[4]), "the documented fields");
        # the new one needs all of them
        assertEq(("date", "delivery_method", "organization_id", "package_ids", "salesorder_id", "shipment_number",
                "tracking_number"),
            sort(map $1.key, DataProviderActionCatalog::getAppActionEx("ZohoInventory", "create-shipment-order")
                .options.pairIterator(), $1.value.required), "the form of a new shipment order");
    }

    #! The refund is made for the date that is given, in all time zones; what has no date is refused
    private refundDateTest() {
        hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("ZohoInvoice",
            "refund-payment");
        assertEq("string", action.options.date.type.getName(), "the type of the option");
        assertTrue(action.options.date.required, "the option is required");
        assertRegex("YYYY-MM-DD", action.options.date.desc);

        AbstractDataProvider prov = providers.ZohoInvoice.getChildProviderEx("refund-payment");
        list<auto> expected = Actions.ZohoInvoice."refund-payment";
        hash<auto> options = getOptions("ZohoInvoice", action, expected[0]);
        TimeZone tz = TimeZone::get();
        on_exit set_thread_tz(tz);
        foreach string zone in (("UTC", "Asia/Tokyo", "America/Los_Angeles")) {
            set_thread_tz(new TimeZone(zone));
            # a text, from the form or from another step
            foreach string value in (("2026-12-26", "20261226", "2026-12-26 23:30:00", "2026-12-26T00:30:00+09:00",
                    "2026-12-26T23:30:00-08:00", "2026-12-26T23:00:00.000Z")) {
                sent("ZohoInvoice", prov, options + {"date": value}, expected, sprintf("%s: %y", zone, value));
            }
            # a date from another step: the date in the time zone of the value
            foreach date value in ((2026-12-26, 2026-12-26T00:30:00+09:00, 2026-12-26T23:30:00-08:00,
                    2026-12-26T00:30:00Z, 2026-12-26T23:30:00Z)) {
                sent("ZohoInvoice", prov, options + {"date": value}, expected, sprintf("%s: %y", zone, value));
            }
            foreach auto value in (("26.12.2026", "12/26/2026", "2026-02-30", "2026-12", "tomorrow", " ", "P1D", 1D,
                    NULL)) {
                refused(prov, options + {"date": value}, sprintf("%s: %y", zone, value), "date");
            }
            # a number is taken as seconds: a date without quotes, and a time in milliseconds
            foreach auto value in ((20261226, 1798243200000, "1999-12-31", "2101-01-01")) {
                refused(prov, options + {"date": value}, sprintf("%s: %y", zone, value), "between 2000 and 2100");
            }
            foreach string value in (("2000-01-01", "2100-12-31")) {
                expected[3].date = value;
                sent("ZohoInvoice", prov, options + {"date": value}, expected, sprintf("%s: %y", zone, value));
            }
            expected[3].date = "2026-12-26";
        }
        expected[3].description = "0";
        sent("ZohoInvoice", prov, options + {"description": "0"}, expected, "a description of 0");
        remove expected[3].description;
        sent("ZohoInvoice", prov, options + {"description": ""}, expected, "an empty description");
    }

    #! Checks that a request is sent as expected
    private sent(string app, AbstractDataProvider prov, hash<auto> options, list<auto> expected, string what,
            *string organization = "o2") {
        handler.requests = ();
        try {
            request(prov, options);
        } catch (hash<ExceptionInfo> ex) {
            fail(sprintf("%s: %s: %s", what, ex.err, ex.desc));
        }
        checkRequest(app, expected, organization);
    }

    #! Checks that a request raises an exception and sends nothing
    /** @param prov the data provider
        @param options the option values
        @param what the description of the values
        @param option the option that the text of the exception names, if this is to be checked
    */
    private refused(AbstractDataProvider prov, hash<auto> options, string what, *string option) {
        handler.requests = ();
        *string desc;
        try {
            request(prov, options);
        } catch (hash<ExceptionInfo> ex) {
            desc = ex.desc;
        }
        assertTrue(exists desc, what + ": refused");
        if (option) {
            assertRegex(option, desc ?? "", what + ": the text names the option");
        }
        assertEq((), handler.requests, what + ": nothing is sent");
    }
}
