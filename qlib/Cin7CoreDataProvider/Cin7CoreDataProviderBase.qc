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
        #! Statuses of the forms that the service writes in another way, by the name in upper case
        const Statuses = {
            "AUTHORIZED": "AUTHORISED",
            "VOID": "VOIDED",
        };

        #! Statuses of a stock adjustment that the forms had until now, by the name in upper case
        const StockStatuses = {
            "AUTHORIZED": "COMPLETED",
            "AUTHORISED": "COMPLETED",
        };

        #! The fields that the service requires in each line of an order
        const LineRequired = ("ProductID", "SKU", "Name", "Quantity", "Price", "Tax", "TaxRule");

        #! What an error says about a missing field besides its name
        const LineHints = {
            "Tax": "Tax (the amount; enter 0 if there is none)",
            "TaxRule": "TaxRule (in the line or for the whole sale)",
        };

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
        return response.body ?? {};
    }

    #! Checks the Cin7Core API response for errors
    /** @param response the API response hash

        @throw CIN7CORE-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Cin7Core API returns errors with status codes >= 400
        if (response.status_code >= 400) {
            string err_msg = getErrorMessage(response.body)
                ?? sprintf("Cin7Core API error (HTTP %d)", response.status_code);
            @debug(log(LoggerLevel::DEBUG, "checkResponse: Cin7Core API error: %s (status: %d)",
                err_msg, response.status_code));
            throw "CIN7CORE-API-ERROR", err_msg, response.body;
        }
    }

    #! Formats a date value for the body of a request to the Cin7Core API
    /** @param val the date value to format
        @return the day in ISO 8601 format, at midnight and without a time zone (YYYY-MM-DDT00:00:00)

        The dates in request bodies are days: the day of an order, a shipment, a payment, or a stock adjustment.  The
        day is the one that the date has in its own time zone, as converting it could make another day of it; the
        dates in query strings are times, and are sent in UTC (see @ref buildQueryString()).
    */
    static string formatDate(date val) {
        return val.format("YYYY-MM-DD") + "T00:00:00";
    }

    #! Returns the fields of a hash that have a value; values of any type can be added to the result
    /** An empty text is no value: a field that is left empty in a form does not overwrite the one of the service
    */
    private static hash<auto!> getWithValues(hash<auto> h) {
        hash<auto!> rv = {};
        map rv{$1.key} = $1.value, h.pairIterator(), exists $1.value && $1.value !== "";
        return rv;
    }

    #! Returns a status of a form as the service writes it
    /** @param status the status of the form, which can have another spelling
        @param other statuses that have another name in the service, by the name in upper case
    */
    private static string getStatus(string status, hash<string, string> other = {}) {
        string rv = status.upr();
        return other{rv} ?? Statuses{rv} ?? rv;
    }

    #! Returns the field for a location: the service takes its name, or its ID in another field
    private static hash<auto> getLocation(*string location) {
        if (!location.val()) {
            return {};
        }
        return location =~ /^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/i
            ? {"LocationID": location}
            : {"Location": location};
    }

    #! Logs the fields of a form that have a value but that the service does not take
    /** @param values the values of the form, or its lines
        @param names the names of the fields
    */
    private logNotTaken(*softlist<auto> values, softlist<string> names) {
        foreach string name in (names) {
            if (select values, $1{name}.val()) {
                log(LoggerLevel::WARN, "%s: the field %y has a value, but Cin7 Core does not take it", getName(),
                    name);
            }
        }
    }

    #! Refuses filters that the service does not have
    /** Without the filter, the search would give the records of everybody
        @param search_options the options of the search
        @param names the names of the filters
        @param when when the service does not have them

        @throw CIN7CORE-FILTER-ERROR one of the filters has a value
    */
    private checkFilters(*hash<auto> search_options, softlist<string> names, string when = "here") {
        if (*list<string> used = select names, search_options{$1}.val()) {
            throw "CIN7CORE-FILTER-ERROR", sprintf("Cin7 Core cannot filter by %s %s; leave the field empty",
                (map sprintf("%y", $1), used).join(", "), when);
        }
    }

    #! Returns the lines or the additional charges of an order as the service takes them
    /** They are checked before anything is sent, as an order needs a second request after the one for its sale
        @param lines the lines of the form
        @param tax_rule the tax rule of the sale, which is used for lines without their own
        @param what the name of a line in an error
        @param required the names of the fields that the service requires

        @throw CIN7CORE-LINE-ERROR a line has no value for a required field, or a quantity below 1
    */
    private static list<hash<auto>> getOrderLines(list<auto> lines, *string tax_rule, string what = "line",
            list<string> required = LineRequired) {
        code get = hash<auto> sub (hash<auto> line, int number) {
            hash<auto!> rv = getWithValues(line);
            if (!rv.TaxRule.val() && tax_rule.val()) {
                rv.TaxRule = tax_rule;
            }
            if (*list<string> missing = select required, !exists rv{$1}) {
                throw "CIN7CORE-LINE-ERROR", sprintf("%s %d has no value for %s; nothing was sent to Cin7 Core", what,
                    number, (map LineHints{$1} ?? $1, missing).join(", "));
            }
            if (rv.Quantity < 1) {
                throw "CIN7CORE-LINE-ERROR", sprintf("%s %d has the quantity %y, but Cin7 Core takes no quantity "
                    "below 1; nothing was sent to Cin7 Core", what, number, rv.Quantity);
            }
            return rv;
        };
        return map get($1, $# + 1), lines;
    }

    #! Returns the reason of the service for refusing a request
    /** @param ex the exception of the request
    */
    private static string getReason(hash<ExceptionInfo> ex) {
        auto body = ex.arg.typeCode() == NT_HASH ? ex.arg.body : NOTHING;
        return getErrorMessage(body) ?? sprintf("%s: %s", ex.err, ex.desc);
    }

    #! Returns the error message in an answer of the service, if any
    private static *string getErrorMessage(auto body) {
        if (body.typeCode() == NT_LIST) {
            body = body[0];
        }
        if (body.typeCode() == NT_HASH) {
            # Cin7Core error format varies
            return body.Exception ?? body.ErrorMessage ?? body.Message ?? body.error;
        }
        return body.typeCode() == NT_STRING && body.val() ? body : NOTHING;
    }

    #! Returns @ref True if the service refused a request, so that it changed nothing
    /** Without an answer, or with an error of the server, it is not known
    */
    private static bool isRefused(hash<ExceptionInfo> ex) {
        *softint status = ex.arg.typeCode() == NT_HASH ? ex.arg.status_code : NOTHING;
        return status >= 400 && status < 500;
    }

    #! Checks that the order of a sale can get its products and charges
    /** The service takes them only for a draft, after the quote.  It is not documented if they replace the ones that
        the order has or are added to them, so an order that has some already is not sent again.

        @param sale the sale as the service gives it in \c /sale
        @param state what was changed until now, for the message

        @throw CIN7CORE-ORDER-ERROR the order cannot get them
    */
    private static checkEmptyOrder(hash<auto> sale, string state = "Nothing was changed") {
        string status = sale.Order.Status ?? "";
        *string reason;
        if (!inlist(status, ("DRAFT", "NOT AVAILABLE"))) {
            reason = sprintf("has %s, and Cin7 Core changes an order only while it is a draft",
                status ? sprintf("the status %y", status) : "no status");
        } else if (sale.Order.Lines || sale.Order.AdditionalCharges) {
            reason = "has products or charges already, and it is not known if Cin7 Core would replace them or add to "
                "them; change the order in Cin7 Core";
        } else if (sale.SkipQuote === False && sale.Quote.Status.val() && sale.Quote.Status != "AUTHORISED") {
            reason = sprintf("cannot get products yet: the quote has the status %y; authorise it in Cin7 Core first",
                sale.Quote.Status);
        }
        if (reason) {
            throw "CIN7CORE-ORDER-ERROR", sprintf("the order of the sale %s %s. %s", getSaleLabel(sale), reason,
                state);
        }
    }

    #! Returns the number and the ID of a sale for a message
    private static string getSaleLabel(hash<auto> sale) {
        *string number = sale.Order.SaleOrderNumber;
        return number.val() ? sprintf("%s (ID %s)", number, sale.ID) : sprintf("with the ID %s", sale.ID);
    }

    #! Returns the sales of the list of sales for a search
    /** @param search_options the filters of the form: \c SaleID, \c SaleOrderNumber, \c Customer, \c Status,
        \c ModifiedSince, \c CreatedSince, \c Page and \c Limit
        @param search a text that the service looks for in the numbers of the sale and of its documents

        @return the sales as the service gives them in \c /saleList
    */
    private list<hash<auto>> getListedSales(*hash<auto> search_options, *string search) {
        if (search_options.SaleID.val()) {
            # the list cannot be filtered by the ID
            search = doGet("/sale/order", {"SaleID": search_options.SaleID}).SaleOrderNumber;
            if (!search.val()) {
                return ();
            }
        }
        hash<auto> params = getWithValues({
            # the service looks for the text in several fields, so the ones that are wanted are compared afterwards
            "Search": search ?? (search_options.SaleOrderNumber.val()
                ? search_options.SaleOrderNumber
                : search_options.Customer),
            "UpdatedSince": search_options.ModifiedSince,
            "CreatedSince": search_options.CreatedSince,
        }) + getPageParams(search_options);
        if (search_options.Status.val()) {
            string status = getStatus(search_options.Status);
            # a draft and an authorised one are orders; the sale has other statuses
            params{inlist(status, ("DRAFT", "AUTHORISED")) ? "OrderStatus" : "Status"} = status;
        }
        *list<auto> sales = doGet("/saleList", params).SaleList;
        if (search_options.SaleID.val()) {
            sales = select sales, $1.SaleID == search_options.SaleID;
        }
        if (search_options.SaleOrderNumber.val()) {
            sales = select sales, $1.OrderNumber == search_options.SaleOrderNumber;
        }
        if (search_options.Customer.val()) {
            sales = select sales, $1.Customer == search_options.Customer;
        }
        return sales ?? ();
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

    #! Returns the fulfilment of a sale
    /** @param sale_id the ID of the sale
        @param task_id the ID of the fulfilment; without it, the sale must have exactly one that is not voided

        @throw CIN7CORE-FULFILMENT-ERROR the sale has no such fulfilment, or it has several
    */
    private hash<auto> getSaleFulfilment(string sale_id, *string task_id) {
        *list<auto> all = doGet("/sale/fulfilment", {"SaleID": sale_id}).Fulfilments;
        list<auto> found = (task_id.val()
            ? (select all, $1.TaskID == task_id)
            : (select all, $1.FulFilmentStatus != "VOIDED")) ?? ();
        if (found.size() == 1) {
            return found[0];
        }
        if (!found) {
            throw "CIN7CORE-FULFILMENT-ERROR", task_id.val()
                ? sprintf("the sale %y has no fulfilment with the task ID %y", sale_id, task_id)
                : sprintf("the sale %y has no fulfilment yet; its order must be authorised first", sale_id);
        }
        throw "CIN7CORE-FULFILMENT-ERROR", sprintf("the sale %y has %d fulfilments; enter the task ID of one of them: "
            "%s", sale_id, found.size(),
            (map sprintf("%s (number %s)", $1.TaskID, $1.FulfillmentNumber ?? "-"), found).join(", "));
    }

    #! Returns a pack with the field names of @ref Cin7CoreSalePackDataType
    /** @param pack the pack as the service gives it in \c /sale/fulfilment/pack or in \c /sale/fulfilment
        @param task_id the ID of the fulfilment
        @param sale_id the ID of the sale

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getPack(*hash<auto> pack, string task_id, string sale_id) {
        code get = hash<auto> sub (hash<auto> line) {
            return line + getWithValues({"Batch": line.BatchSN});
        };
        return {
            "TaskID": task_id,
            "SaleID": sale_id,
            "Status": pack.Status,
            "Lines": (map get($1), pack.Lines) ?? (),
        };
    }

    #! Returns the complete sale with the field names of @ref Cin7CoreSaleDataType
    /** @param sale the sale as the service gives it in \c /sale; its own fields stay
        @param order the order as the service gives it in \c /sale/order, if it is newer than the one in the sale

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getSale(hash<auto> sale, *hash<auto> order) {
        order = order ?? sale.Order;
        return sale + getWithValues({
            "SaleOrderNumber": order.SaleOrderNumber,
            "CustomerName": sale.Customer,
            "Currency": sale.CustomerCurrency,
            "TaxInclusive": exists sale.TaxCalculation ? sale.TaxCalculation.lwr() == "inclusive" : NOTHING,
            "Total": order.Total,
            "TotalBeforeTax": order.TotalBeforeTax,
            "TaxTotal": order.Tax,
            "Lines": order.Lines,
            "Fulfilments": (map $1 + getFulfilment($1, sale.ID, order.SaleOrderNumber, getShipment($1)),
                sale.Fulfilments),
            "Invoices": (map $1 + getInvoice($1, sale.ID, sale.Customer), sale.Invoices),
            "CreditNotes": (map $1 + getCreditNote($1, sale.ID, sale.Customer), sale.CreditNotes),
        });
    }

    #! Returns the shipments of a fulfilment as one, with all its tracking numbers
    static *hash<auto> getShipment(hash<auto> fulfilment) {
        *list<auto> shipments = fulfilment.Ship.Lines;
        if (!shipments) {
            return;
        }
        return shipments[0] + {
            "Carrier": getDistinct(map $1.Carrier, shipments),
            "TrackingNumber": getDistinct(map $1.TrackingNumber, shipments),
        };
    }

    #! Returns the values of a list, each of them once, for a text
    private static *string getDistinct(*list<auto> values, string separator = ", ") {
        *hash<auto> distinct = map {$1: True}, values, $1.val();
        return distinct ? (keys distinct).join(separator) : NOTHING;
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

    #! Returns the lines of a stock adjustment as the service takes them
    /** @param lines the lines of the form
        @param location the location of the form, which the service takes with each line

        @throw CIN7CORE-LINE-ERROR a quantity is below 0
    */
    private list<hash<auto>> getStockLines(list<auto> lines, *string location) {
        # an adjustment of an earlier version can have differences as quantities
        if (*hash<auto> line = (select lines, $1.Quantity < 0)[0]) {
            throw "CIN7CORE-LINE-ERROR", sprintf("the quantity of the product %y is %g, but it is the new stock "
                "quantity and not a difference. Nothing was changed", line.SKU ?? line.ProductID ?? line.Name,
                line.Quantity);
        }
        logNotTaken(lines, "Bin");
        code get = hash<auto> sub (hash<auto> line) {
            return getWithValues({
                "ProductID": line.ProductID,
                "SKU": line.SKU,
                "ProductName": line.Name,
                "Quantity": line.Quantity,
                "UnitCost": line.UnitCost,
                "BatchSN": line.Batch,
                "ExpiryDate": exists line.ExpiryDate ? formatDate(line.ExpiryDate) : NOTHING,
            }) + getLocation(location);
        };
        return map get($1), lines;
    }

    #! Returns a stock adjustment with the field names of @ref Cin7CoreStockAdjustmentDataType
    /** @param adjustment the stock adjustment as the service gives it in \c /stockadjustment or in
        \c /stockadjustmentList, where it has no lines

        @since Cin7CoreDataProvider 1.5
    */
    static hash<auto> getStockAdjustment(hash<auto> adjustment) {
        list<auto> lines = (adjustment.ExistingStockLines ?? ()) + (adjustment.NewStockLines ?? ())
            + (adjustment.Lines ?? ());
        code get = hash<auto> sub (hash<auto> line) {
            return line + getWithValues({
                "Name": line.ProductName,
                "Batch": line.BatchSN,
                # a line of a product that is in stock has its new quantity under this name
                "Quantity": line.Quantity ?? line.Adjustment,
            });
        };
        return {
            "TaskID": adjustment.TaskID,
            "AdjustmentNumber": adjustment.StocktakeNumber,
            "Status": adjustment.Status,
            "AdjustmentDate": adjustment.EffectiveDate,
            "Location": lines[0].Location,
            "Account": adjustment.Account,
            "Reason": adjustment.Comment,
            "Reference": adjustment.Reference,
            "Lines": (map get($1), lines) ?? (),
        };
    }

    #! Returns the status of a stock adjustment for a request
    /** @throw CIN7CORE-STATUS-ERROR the status cannot be set
    */
    private static string getStockStatus(string status) {
        string rv = getStatus(status);
        # an adjustment that was saved with such a name can have differences as quantities
        if (StockStatuses{rv}) {
            throw "CIN7CORE-STATUS-ERROR", sprintf("the status %y is not used any more: the quantity of a line is the "
                "new stock quantity of the product and not a difference; check the quantities of the lines and set the "
                "status to \"COMPLETED\"", status);
        }
        if (!inlist(rv, ("DRAFT", "COMPLETED"))) {
            throw "CIN7CORE-STATUS-ERROR", sprintf("the status %y cannot be set; use \"DRAFT\" or \"COMPLETED\", or "
                "void the stock adjustment with \"Delete stock adjustment\"", status);
        }
        return rv;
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

        @return a list of allowed values, or @ref NOTHING for an unsupported type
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
            auto response = doGet("/saleList", {"Page": 1, "Limit": 50});
            list<auto> sales;
            if (response.typeCode() == NT_HASH && response.SaleList.typeCode() == NT_LIST) {
                sales = response.SaleList;
            }
            foreach hash<auto> sale in (sales) {
                string display_name = sale.OrderNumber ?? sale.SaleID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": sale.Status ?? "",
                    "desc": sprintf("Sale %s (%s)", display_name, sale.Status ?? "unknown"),
                    "value": sale.SaleID,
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
            auto response = doGet("/ref/location", {"Page": 1, "Limit": 50});
            list<auto> locations;
            if (response.typeCode() == NT_HASH && response.LocationList.typeCode() == NT_LIST) {
                locations = response.LocationList;
            }
            foreach hash<auto> location in (locations) {
                string display_name = location.Name ?? location.ID;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": location.IsDefault ? "Default location" : "",
                    "desc": sprintf("%s (%s)", display_name, location.ID),
                    # a sale only takes the name
                    "value": display_name,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceLocations: error fetching locations: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

} # namespace Cin7CoreDataProvider
