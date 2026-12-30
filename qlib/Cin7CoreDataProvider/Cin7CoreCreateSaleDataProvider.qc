# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreCreateSaleDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Data provider for creating a sale/order
public class Cin7CoreCreateSaleDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create-sale",
            "desc": "Creates a new sale/order in Cin7Core",
            "type": "Cin7CoreCreateSaleDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static Cin7CoreCreateSaleRequestDataType RequestType();

        #! Response type
        static Cin7CoreSaleDataType ResponseType();
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) : Cin7CoreDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "create-sale";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Creates a new sale/order in Cin7Core";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.Customer.val(), "Customer is required");
        @assert(req.Location.val(), "Location is required");

        logNotTaken(req, "RequiredBy");
        # the service takes the lines in a second request, so they are checked before the first one
        *list<hash<auto>> lines = req.Lines ? getOrderLines(req.Lines, req.TaxRule) : NOTHING;

        *hash<auto> sale = req.ExternalID.val() ? findSale(req.ExternalID, exists lines) : NOTHING;
        if (!sale) {
            hash<auto> body = getWithValues(req{"Customer", "Contact", "Phone", "Email", "BillingAddress",
                "ShippingAddress", "Location", "TaxRule", "TaxInclusive", "Terms", "Carrier"});
            if (exists req.SaleOrderDate) body.SaleOrderDate = Cin7CoreDataProviderBase::formatDate(req.SaleOrderDate);
            if (exists req.ShipBy) body.ShipBy = Cin7CoreDataProviderBase::formatDate(req.ShipBy);
            if (req.ExternalID.val()) body.ExternalID = req.ExternalID;
            # an order takes no lines before its quote is authorised or skipped
            if (lines) body.SkipQuote = True;

            @debug(log(LoggerLevel::DEBUG, "doRequestImpl: creating sale for customer %y", body.Customer));
            sale = doPost("/sale", body);
            @debug(log(LoggerLevel::DEBUG, "doRequestImpl: created sale %y", sale.ID));
        }

        string advice = !lines
            ? ""
            : (req.ExternalID.val()
                ? "; start the step again and it goes on with this sale"
                : "; add the products with \"Update sale\" and this ID. Starting this step again makes a second sale");
        if (req.Currency.val() && sale.CustomerCurrency.val() && req.Currency.upr() != sale.CustomerCurrency.upr()) {
            throw "CIN7CORE-SALE-INCOMPLETE", sprintf("Sale %s was created%s: its currency is %s and not %s, as "
                "Cin7 Core takes it from the customer%s", getSaleLabel(sale),
                lines ? ", but has no products yet" : "", sale.CustomerCurrency, req.Currency,
                # with the same currency, the step would end here again
                lines && req.ExternalID.val()
                    ? sprintf("; enter the currency %s and start the step again, or void the sale with \"Delete sale\"",
                        sale.CustomerCurrency)
                    : advice);
        }
        if (!lines) {
            return getSale(sale);
        }
        hash<auto> order;
        try {
            order = doPost("/sale/order", {
                "SaleID": sale.ID,
                "CombineAdditionalCharges": False,
                "Memo": "",
                "Status": "DRAFT",
                "Lines": lines,
            });
        } catch (hash<ExceptionInfo> ex) {
            rethrow "CIN7CORE-SALE-INCOMPLETE", sprintf("Sale %s was created, but %s: %s%s", getSaleLabel(sale),
                isRefused(ex)
                    ? "has no products yet"
                    : "it is not known if it has its products, as the answer to the request for them is missing",
                getReason(ex), advice), ex.arg;
        }
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: added %d lines to sale %y", lines.size(), sale.ID));
        return getSale(sale, order);
    }

    #! Returns the sale with the given external ID if it still needs its products
    /** @param external_id the ID that the user gave to the sale
        @param has_lines if there are products for the sale

        @throw CIN7CORE-SALE-EXISTS there is such a sale already, and there is nothing to add to it
        @throw CIN7CORE-ORDER-ERROR there is such a sale without products, but the service does not take them
    */
    private *hash<auto> findSale(string external_id, bool has_lines) {
        # it is not documented if the service compares the whole ID, so the largest page is read and compared here
        *list<auto> found = doGet("/saleList", {"Page": 1, "Limit": MaxPageSize, "ExternalID": external_id}).SaleList;
        found = select found, $1.ExternalID == external_id && $1.Status != "VOIDED";
        if (!found) {
            return;
        }
        *hash<auto> sale;
        if (has_lines && found.size() == 1) {
            sale = doGet("/sale", {"ID": found[0].SaleID});
            if (!sale.Order.Lines) {
                checkEmptyOrder(sale);
                return sale;
            }
        }
        throw "CIN7CORE-SALE-EXISTS", sprintf("there is already a sale with the external ID %y: %s; no other one was "
            "created", external_id, (map sprintf("%s (ID %s)", $1.OrderNumber, $1.SaleID), found).join(", "));
    }

    #! Returns the request type
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace Cin7CoreDataProvider
