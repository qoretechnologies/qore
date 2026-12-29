# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Base class for Cin7Core data providers
public class Cin7CoreDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Cin7Core data providers
        const BaseConstructorOptions = {
            "cin7corerestclient": <DataProviderOptionInfo>{
                "display_name": "Cin7Core REST client",
                "short_desc": "The Cin7CoreRestClientIo object",
                "type": AbstractDataProviderType::get(new Type("Cin7CoreRestClient::Cin7CoreRestClientIo")),
                "desc": "The `Cin7CoreRestClientIo` object to use for API calls",
            },
            "cin7corerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Cin7Core REST client options",
                "short_desc": "Options for creating a Cin7CoreRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `Cin7CoreRestClientIo` object if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "account_id": <DataProviderOptionInfo>{
                "display_name": "Account ID",
                "short_desc": "Cin7Core Account ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "The Cin7Core Account ID for authentication",
                "sensitive": True,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "Cin7Core API Key",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "The Cin7Core Application/API Key for authentication",
                "sensitive": True,
            },
        };
    }

    private {
        #! The REST client object for API calls
        Cin7CoreRestClient::Cin7CoreRestClientIo rest;

        #! The connection object, if applicable
        *Cin7CoreRestClient::Cin7CoreRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) {
        @assert(rest, "REST client cannot be null");
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) {
        @assert(conn, "connection cannot be null");
        self.conn = conn;
        rest = conn.getAsync();
        @assert(rest, "REST client from connection cannot be null");
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.cin7corerestclient) {
            rest = copts.cin7corerestclient;
        } else {
            hash<auto> client_opts = copts.cin7corerestclient_options ?? {};
            if (copts.account_id) {
                client_opts.account_id = copts.account_id;
            }
            if (copts.apikey) {
                client_opts.apikey = copts.apikey;
            }
            rest = new Cin7CoreRestClient::Cin7CoreRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    Cin7CoreRestClient::Cin7CoreRestClientIo getRestClient() {
        return rest;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership)
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the connection, if any
    *Cin7CoreRestClient::Cin7CoreRestConnection getConnection() {
        return conn;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the owner check, then the REST client (read once here), which gets the logger only if the caller may give it
        # to it, and the logger of the provider, which its child providers get: all or nothing (qore#9623)
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Makes a GET request to the Cin7Core API
    /** @param path the API path
        @param params optional query parameters
        @return the response data (can be hash or list depending on endpoint)

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    auto doGet(string path, *hash<auto> params) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doGet: GET %s with params: %y", path, http_mask_value(params)));
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        hash<auto> response = rest.restGet(url);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doGet: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                # Cin7Core uses ISO format for dates, in UTC and without a time zone marker
                if (val.typeCode() == NT_DATE) {
                    val = gmtime(val).format("YYYY-MM-DDTHH:mm:SS");
                }
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Makes a POST request to the Cin7Core API
    /** @param path the API path
        @param body the request body
        @return the response data

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPost: POST %s with body: %y", path, http_mask_value(body)));
        hash<auto> response = rest.restPost(path, body);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPost: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a PUT request to the Cin7Core API
    /** @param path the API path
        @param body the request body
        @return the response data

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPut: PUT %s with body: %y", path, http_mask_value(body)));
        hash<auto> response = rest.restPut(path, body);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPut: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a DELETE request to the Cin7Core API
    /** @param path the API path
        @param params optional query parameters
        @return the response data

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path, *hash<auto> params) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doDelete: DELETE %s", path));
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        hash<auto> response = rest.restDel(url, NOTHING);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doDelete: success"));
        return response.body;
    }

    #! Checks the Cin7Core API response for errors
    /** @param response the API response hash

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Cin7Core API returns errors with status codes >= 400
        if (response.status_code >= 400) {
            string err_msg;
            # Cin7Core error format varies
            if (response.body.Exception) {
                err_msg = response.body.Exception;
            } else if (response.body.ErrorMessage) {
                err_msg = response.body.ErrorMessage;
            } else if (response.body.Message) {
                err_msg = response.body.Message;
            } else if (response.body.error) {
                err_msg = response.body.error;
            } else if (response.body.typeCode() == NT_STRING) {
                err_msg = response.body;
            } else {
                err_msg = sprintf("Cin7Core API error (HTTP %d)", response.status_code);
            }
            @debug(log(LoggerLevel::DEBUG, "checkResponse: Cin7Core API error: %s (status: %d)",
                err_msg, response.status_code));
            throw "CIN7CORE-API-ERROR", err_msg, response.body;
        }
    }

    #! Formats a date value for the Cin7Core API
    /** @param val the date value to format
        @return the formatted date string in ISO 8601 format without timezone (YYYY-MM-DDTHH:mm:SS)

        Cin7Core API expects dates in ISO 8601 format: yyyy-MM-ddTHH:mm:ss.fff
        This method is for request bodies and does not convert the time zone; dates in query strings are sent in UTC (see
        @ref buildQueryString()).
    */
    static string formatDate(date val) {
        return format_date("YYYY-MM-DDTHH:mm:SS", val);
    }

    #! Returns the parameters for a page of a list
    private hash<auto> getPageParams(*hash<auto> search_options) {
        return {
            "Page": search_options.Page.val() ? search_options.Page : 1,
            "Limit": search_options.Limit.val() ? search_options.Limit : DefaultPageSize,
        };
    }

    #! Returns a page of a list that the service gives as a whole
    private list<hash<auto>> getPage(*list<auto> records, *hash<auto> search_options) {
        hash<auto> page = getPageParams(search_options);
        int start = (page.Page - 1) * page.Limit;
        return records[start..(start + page.Limit - 1)] ?? ();
    }

    #! Returns the invoices of a sale with the field names of @ref Cin7CoreInvoiceDataType; makes one request
    /** @param sale the sale as the service gives it in \c /saleList
    */
    private list<hash<auto>> getSaleInvoices(hash<auto> sale) {
        *list<auto> invoices = doGet("/sale/invoice", {"SaleID": sale.SaleID}).Invoices;
        # the amounts are only documented for the sale; they are those of its invoice if it has only one
        bool single = (select invoices, $1.Status != "VOIDED").size() == 1;
        code get = hash<auto> sub (hash<auto> invoice) {
            if (single && invoice.Status != "VOIDED") {
                invoice.Total = invoice.Total ?? sale.SaleInvoicesTotalAmount;
                # refunds are subtracted from the amount of the sale
                invoice.Paid = invoice.Paid ?? (sale.CreditNoteNumber.val() ? NOTHING : sale.PaidAmount);
            }
            return getInvoice(invoice, sale.SaleID, sale.Customer);
        };
        return (map get($1), invoices) ?? ();
    }

    #! Returns the credit notes of a sale with the field names of @ref Cin7CoreCreditNoteDataType; makes one request
    /** @param sale the sale as the service gives it in \c /saleList
    */
    private list<hash<auto>> getSaleCreditNotes(hash<auto> sale) {
        *list<auto> notes = doGet("/sale/creditnote", {"SaleID": sale.SaleID}).CreditNotes;
        # the amounts are only documented for the sale; the difference is the one of its credit note if it has only one
        bool single = (select notes, $1.Status != "VOIDED").size() == 1;
        code get = hash<auto> sub (hash<auto> note) {
            if (single && note.Status != "VOIDED" && !exists note.Total && exists sale.SaleInvoicesTotalAmount
                && exists sale.InvoiceAmount) {
                note.Total = round(float(sale.SaleInvoicesTotalAmount - sale.InvoiceAmount), 4);
            }
            return getCreditNote(note, sale.SaleID, sale.Customer);
        };
        return (map get($1), notes) ?? ();
    }

    #! Returns a sale of the list of sales with the field names of @ref Cin7CoreSaleDataType
    /** @param sale the sale as the service gives it in \c /saleList

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getSaleFromList(hash<auto> sale) {
        return {
            "ID": sale.SaleID,
            "SaleOrderNumber": sale.OrderNumber,
            "ExternalID": sale.ExternalID,
            "Status": sale.Status,
            "CombinedPickingStatus": sale.CombinedPickingStatus,
            "CombinedPackingStatus": sale.CombinedPackingStatus,
            "CombinedShippingStatus": sale.CombinedShippingStatus,
            "CombinedPaymentStatus": sale.CombinedPaymentStatus,
            "CombinedInvoiceStatus": sale.CombinedInvoiceStatus,
            "CustomerID": sale.CustomerID,
            "CustomerName": sale.Customer,
            "Customer": sale.Customer,
            "SaleOrderDate": sale.OrderDate,
            "ShipBy": sale.ShipBy,
            "Currency": sale.CustomerCurrency,
            "Paid": sale.PaidAmount,
            "LastModifiedOn": sale.Updated,
        };
    }

    #! Returns an invoice of a sale with the field names of @ref Cin7CoreInvoiceDataType
    /** @param invoice the invoice as the service gives it in \c /sale/invoice
        @param sale_id the ID of the sale
        @param customer the name of the customer

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getInvoice(hash<auto> invoice, string sale_id, *string customer) {
        hash<auto!> rv = {
            "ID": invoice.TaskID,
            "SaleID": sale_id,
            "InvoiceNumber": invoice.InvoiceNumber,
            "InvoiceDate": invoice.InvoiceDate,
            "DueDate": invoice.InvoiceDueDate,
            "Status": invoice.Status,
            "Customer": customer,
            "Total": invoice.Total,
            "TotalTax": getTax(invoice),
            "AmountPaid": invoice.Paid,
            "Lines": getLines(invoice.Lines),
        };
        if (exists invoice.Total && exists invoice.Paid) {
            rv.Balance = round(float(invoice.Total - invoice.Paid), 4);
        }
        return rv;
    }

    #! Returns a credit note of a sale with the field names of @ref Cin7CoreCreditNoteDataType
    /** @param note the credit note as the service gives it in \c /sale/creditnote
        @param sale_id the ID of the sale
        @param customer the name of the customer

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getCreditNote(hash<auto> note, string sale_id, *string customer) {
        return {
            "ID": note.TaskID,
            "SaleID": sale_id,
            "CreditNoteNumber": note.CreditNoteNumber,
            "CreditNoteDate": note.CreditNoteDate,
            "Status": note.Status,
            "Customer": customer,
            "Total": note.Total,
            "TotalTax": getTax(note),
            "Lines": getLines(note.Lines),
        };
    }

    #! Returns the tax of an invoice or a credit note
    /** The service gives it with each line and each additional charge
    */
    private static *softfloat getTax(hash<auto> document) {
        if (exists document.Tax) {
            return document.Tax;
        }
        list<auto> taxes = map $1.Tax, (document.Lines ?? ()) + (document.AdditionalCharges ?? ()), exists $1.Tax;
        return taxes ? round(float(foldl $1 + $2, taxes), 4) : NOTHING;
    }

    #! Returns the lines of a document with the fields of @ref Cin7CoreSaleLineItemDataType
    private static list<hash<auto>> getLines(*list<auto> lines) {
        code get = hash<auto> sub (hash<auto> line) {
            return line{keys Cin7CoreSaleLineItemDataType::Fields};
        };
        return (map get($1), lines) ?? ();
    }

    #! Returns a shipment of a sale with the field names of @ref Cin7CoreFulfilmentDataType
    /** @param fulfilment the fulfilment as the service gives it in \c /sale/fulfilment
        @param sale_id the ID of the sale
        @param order_number the number of the sales order
        @param shipment a line of the shipment, which has its own tracking number

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getFulfilment(hash<auto> fulfilment, string sale_id, *string order_number,
            *hash<auto> shipment) {
        # the goods of the fulfilment are in the lines of its last step that has any
        *list<auto> lines = fulfilment.Pack.Lines ? fulfilment.Pack.Lines : fulfilment.Pick.Lines;
        return {
            "TaskID": fulfilment.TaskID,
            "SaleID": sale_id,
            "SaleOrderNumber": order_number,
            "Status": fulfilment.FulFilmentStatus,
            "Location": lines[0].Location,
            "Lines": getLines(lines),
            "Carrier": shipment.Carrier,
            "TrackingNumber": shipment.TrackingNumber,
            "ShippedDate": shipment.ShipmentDate,
        };
    }

    #! Helper method to get client options from constructor options
    static *hash<auto> getClientOptions(*hash<auto> copts) {
        if (!copts) {
            return;
        }
        hash<auto> rv;
        if (copts.account_id) {
            rv.account_id = copts.account_id;
        }
        if (copts.apikey) {
            rv.apikey = copts.apikey;
        }
        foreach string key in (keys copts.cin7corerestclient_options) {
            rv{key} = copts.cin7corerestclient_options{key};
        }
        return rv;
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        @ref getReferenceData()
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "customers": True,
            "suppliers": True,
            "products": True,
            "sales": True,
            "locations": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "customers": return getReferenceCustomers();
            case "suppliers": return getReferenceSuppliers();
            case "products": return getReferenceProducts();
            case "sales": return getReferenceSales();
            case "locations": return getReferenceLocations();
        }
    }

    #! Returns available customers for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCustomers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("/Customer", {"Page": 1, "Limit": 50});
            list<auto> customers;
            if (response.typeCode() == NT_HASH && response.CustomerList.typeCode() == NT_LIST) {
                customers = response.CustomerList;
            }
            foreach hash<auto> customer in (customers) {
                string display_name = customer.Name ?? customer.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": customer.Email ?? "",
                    "desc": sprintf("%s (%s)", display_name, customer.ID),
                    "value": customer.ID,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceCustomers: error fetching customers: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Returns available suppliers for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSuppliers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("/Supplier", {"Page": 1, "Limit": 50});
            list<auto> suppliers;
            if (response.typeCode() == NT_HASH && response.SupplierList.typeCode() == NT_LIST) {
                suppliers = response.SupplierList;
            }
            foreach hash<auto> supplier in (suppliers) {
                string display_name = supplier.Name ?? supplier.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": supplier.Email ?? "",
                    "desc": sprintf("%s (%s)", display_name, supplier.ID),
                    "value": supplier.ID,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceSuppliers: error fetching suppliers: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Returns available products for reference data
    private *list<hash<AllowedValueInfo>> getReferenceProducts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("/Product", {"Page": 1, "Limit": 50});
            list<auto> products;
            if (response.typeCode() == NT_HASH && response.Products.typeCode() == NT_LIST) {
                products = response.Products;
            }
            foreach hash<auto> product in (products) {
                string display_name = product.Name ?? product.SKU ?? product.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": product.SKU ?? "",
                    "desc": sprintf("%s (SKU: %s)", display_name, product.SKU ?? "N/A"),
                    "value": product.ID,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceProducts: error fetching products: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Returns available sales for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSales() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("/SaleList", {"Page": 1, "Limit": 50});
            list<auto> sales;
            if (response.typeCode() == NT_HASH && response.SaleList.typeCode() == NT_LIST) {
                sales = response.SaleList;
            }
            foreach hash<auto> sale in (sales) {
                string display_name = sale.SaleOrderNumber ?? sale.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": sale.Status ?? "",
                    "desc": sprintf("Sale %s (%s)", display_name, sale.Status ?? "unknown"),
                    "value": sale.ID,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceSales: error fetching sales: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Returns available locations for reference data
    private *list<hash<AllowedValueInfo>> getReferenceLocations() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            auto response = doGet("/Location", {"Page": 1, "Limit": 50});
            list<auto> locations;
            if (response.typeCode() == NT_HASH && response.LocationList.typeCode() == NT_LIST) {
                locations = response.LocationList;
            }
            foreach hash<auto> location in (locations) {
                string display_name = location.Name ?? location.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": location.LocationType ?? "",
                    "desc": sprintf("%s (%s)", display_name, location.ID),
                    "value": location.ID,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceLocations: error fetching locations: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }
}

} # namespace Cin7CoreDataProvider
