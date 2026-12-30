# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreUpdateSaleDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Data provider for updating a sale/order
public class Cin7CoreUpdateSaleDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "update-sale",
            "desc": "Updates an existing sale/order in Cin7Core",
            "type": "Cin7CoreUpdateSaleDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static Cin7CoreUpdateSaleRequestDataType RequestType();

        #! Response type
        static Cin7CoreSaleDataType ResponseType();
    }

    private {
        #! The fields of a sale that the service takes and gives with the same name
        const HeaderFields = ("Customer", "CustomerID", "Contact", "Phone", "Email", "DefaultAccount", "SkipQuote",
            "BillingAddress", "ShippingAddress", "ShippingNotes", "TaxRule", "Terms", "PriceTier", "ShipBy",
            "Location", "SaleOrderDate", "Note", "CustomerReference", "CurrencyRate", "SalesRepresentative",
            "Carrier", "ExternalID", "AdditionalAttributes");

        #! The fields that are not kept when the sale gets another customer
        const CustomerFields = ("CustomerID", "Contact", "Phone", "Email", "DefaultAccount", "BillingAddress",
            "ShippingAddress");

        #! The fields that the service requires in each additional charge
        const ChargeRequired = ("Description", "Price", "Quantity", "Tax", "TaxRule");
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
        return "update-sale";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Updates an existing sale/order in Cin7Core";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.ID.val(), "ID is required");

        logNotTaken(req, ("RequiredBy", "InternalComments"));
        *string status = req.Status.val() ? getStatus(req.Status) : NOTHING;
        if (exists status && !inlist(status, ("DRAFT", "AUTHORISED"))) {
            throw "CIN7CORE-STATUS-ERROR", sprintf("the status %y cannot be set; use \"Draft\" or \"Authorised\", or "
                "void the sale with \"Delete sale\"", req.Status);
        }
        *string tax_calculation = req.TaxCalculation.val() ? req.TaxCalculation.lwr() : NOTHING;
        if (exists tax_calculation && !inlist(tax_calculation, ("inclusive", "exclusive"))) {
            throw "CIN7CORE-TAX-ERROR", sprintf("the tax calculation %y is not known; use \"Inclusive\" or "
                "\"Exclusive\"", req.TaxCalculation);
        }

        # the service wants the values of the whole sale, so those that are not given are read first
        hash<auto> sale = doGet("/sale", {"ID": req.ID});
        bool other_customer = req.Customer.val() && trim(req.Customer).lwr() != trim(sale.Customer ?? "").lwr();
        if (!other_customer) {
            checkCurrency(sale, req.Currency, "nothing was changed");
        }
        hash<auto> order = sale.Order ?? {};
        if (!req.Lines && !req.AdditionalCharges && status == order.Status) {
            # the order has this status already
            delete status;
        }
        bool with_order = req.Lines || req.AdditionalCharges || status;
        # everything is checked before the first change
        if (with_order) {
            checkEmptyOrder(sale);
            if (!req.Lines && !req.AdditionalCharges) {
                throw "CIN7CORE-ORDER-ERROR", sprintf("the order of the sale %s has no products yet, so it cannot get "
                    "the status %y; enter its lines. Nothing was changed", getSaleLabel(sale), req.Status);
            }
        }
        *string tax_rule = req.TaxRule.val() ? req.TaxRule : sale.TaxRule;
        *list<hash<auto>> lines = req.Lines ? getOrderLines(req.Lines, tax_rule) : NOTHING;
        *list<hash<auto>> charges = req.AdditionalCharges
            ? getOrderLines(req.AdditionalCharges, tax_rule, "additional charge", ChargeRequired)
            : NOTHING;

        hash<auto> changes = getWithValues(req{"Customer", "Location", "CurrencyRate", "TaxRule", "Terms",
            "PriceTier", "ShippingAddress", "BillingAddress", "ShippingNotes", "CustomerReference", "Carrier",
            "SalesRepresentative"});
        if (exists req.SaleOrderDate) changes.SaleOrderDate = Cin7CoreDataProviderBase::formatDate(req.SaleOrderDate);
        if (exists req.ShipBy) changes.ShipBy = Cin7CoreDataProviderBase::formatDate(req.ShipBy);
        if (req.Comments.val()) changes.Note = req.Comments;
        if (exists tax_calculation) changes.TaxInclusive = tax_calculation == "inclusive";

        if (changes) {
            hash<auto> body = getWithValues(sale{HeaderFields}) + {
                "ID": req.ID,
            };
            if (sale.TaxCalculation.val()) {
                body.TaxInclusive = sale.TaxCalculation.lwr() == "inclusive";
            }
            if (other_customer) {
                # these belong to the customer until now
                body -= CustomerFields;
            }
            @debug(log(LoggerLevel::DEBUG, "doRequestImpl: updating sale %y", req.ID));
            sale = doPut("/sale", body + changes);
            @debug(log(LoggerLevel::DEBUG, "doRequestImpl: updated sale %y", sale.ID));
            checkCurrency(sale, req.Currency, "the sale was changed" + (with_order ? ", but its order was not" : ""));
            # the order can have changed since the sale was read
            if (with_order && sale.Order) {
                checkEmptyOrder(sale, "The sale was changed, but its order was not");
            }
        }
        if (!with_order) {
            return getSale(sale);
        }

        try {
            order = doPost("/sale/order", {
                "SaleID": req.ID,
                "CombineAdditionalCharges": False,
                "Memo": order.Memo ?? "",
                "Status": status ?? "DRAFT",
                "Lines": lines ?? (),
                "AdditionalCharges": charges ?? (),
            });
        } catch (hash<ExceptionInfo> ex) {
            if (!changes) {
                rethrow;
            }
            rethrow "CIN7CORE-SALE-INCOMPLETE", sprintf("Sale %s was updated, but %s: %s", getSaleLabel(sale),
                isRefused(ex)
                    ? "its order was not"
                    : "it is not known if its order was, as the answer to the request for it is missing",
                getReason(ex)), ex.arg;
        }
        return getSale(sale, order);
    }

    #! Checks the currency of the sale, which the service takes from the customer
    private checkCurrency(hash<auto> sale, *string currency, string state) {
        if (currency.val() && sale.CustomerCurrency.val() && currency.upr() != sale.CustomerCurrency.upr()) {
            throw "CIN7CORE-CURRENCY-ERROR", sprintf("the currency of the sale is %s and not %s, as Cin7 Core takes it "
                "from the customer; %s", sale.CustomerCurrency, currency, state);
        }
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

#! Request data type for updating a sale
public class Cin7CoreUpdateSaleRequestDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "ID": {
                "type": StringType,
                "display_name": "Sale ID",
                "short_desc": "The sale ID to update",
                "desc": "The unique identifier (GUID) of the sale to update",
                "required": True,
                "ref_data": "sales",
            },
            "Customer": {
                "type": StringOrNothingType,
                "display_name": "Customer",
                "short_desc": "Customer name",
                "desc": "The customer name for this sale. With another customer, the contact, the addresses and the "
                    "account of the one until now are not kept",
            },
            "SaleOrderDate": {
                "type": DateOrNothingType,
                "display_name": "Sale order date",
                "short_desc": "Date of the order",
                "desc": "The date when the sale order was created",
            },
            "ShipBy": {
                "type": DateOrNothingType,
                "display_name": "Ship by",
                "short_desc": "Ship by date",
                "desc": "The date by which the order should be shipped",
            },
            "RequiredBy": {
                "type": DateOrNothingType,
                "display_name": "Required by",
                "short_desc": "Required by date",
                "desc": "The date by which the customer requires the order. Cin7 Core does not take it here, so it is "
                    "not sent; use the ship by date",
            },
            "Location": {
                "type": StringOrNothingType,
                "display_name": "Location",
                "short_desc": "Warehouse location",
                "desc": "The name of the warehouse location for this sale",
                "ref_data": "locations",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Sale status",
                "desc": "The status of the order: `Draft` or `Authorised`. To void the sale, use \"Delete sale\". An "
                    "order that already has products, like that of a sale that \"Create sale\" made with lines, cannot "
                    "get a status here: authorise it in Cin7 Core",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "Draft", "desc": "Draft order"},
                    <AllowedValueInfo>{"value": "Authorised", "desc": "Authorised order"},
                ),
                # other spellings are understood, too, and any other status is refused with a hint
                "allowed_values_creatable": True,
            },
            "Currency": {
                "type": StringOrNothingType,
                "display_name": "Currency",
                "short_desc": "Currency code",
                "desc": "The currency code for this sale (e.g., USD, EUR). Cin7 Core takes the currency from the "
                    "customer: if it is another one, the step ends with an error",
            },
            "CurrencyRate": {
                "type": FloatOrNothingType,
                "display_name": "Currency rate",
                "short_desc": "Exchange rate",
                "desc": "The currency exchange rate",
            },
            "TaxRule": {
                "type": StringOrNothingType,
                "display_name": "Tax rule",
                "short_desc": "Tax rule",
                "desc": "The tax rule to apply",
            },
            "TaxCalculation": {
                "type": StringOrNothingType,
                "display_name": "Tax calculation",
                "short_desc": "Tax calculation method",
                "desc": "How taxes should be calculated (Inclusive, Exclusive)",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "Inclusive", "desc": "The prices include the tax"},
                    <AllowedValueInfo>{"value": "Exclusive", "desc": "The tax is added to the prices"},
                ),
                # the case of the letters does not matter
                "allowed_values_creatable": True,
            },
            "Terms": {
                "type": StringOrNothingType,
                "display_name": "Terms",
                "short_desc": "Payment terms",
                "desc": "Payment terms for this sale",
            },
            "PriceTier": {
                "type": StringOrNothingType,
                "display_name": "Price tier",
                "short_desc": "Price tier",
                "desc": "The price tier for this sale",
            },
            "ShippingAddress": {
                "type": new Cin7CoreAddressDataType(AutoHashOrNothingType),
                "display_name": "Shipping address",
                "short_desc": "Shipping address",
                "desc": "The shipping address for this sale",
            },
            "BillingAddress": {
                "type": new Cin7CoreAddressDataType(AutoHashOrNothingType),
                "display_name": "Billing address",
                "short_desc": "Billing address",
                "desc": "The billing address for this sale",
            },
            "ShippingNotes": {
                "type": StringOrNothingType,
                "display_name": "Shipping notes",
                "short_desc": "Shipping notes",
                "desc": "Notes for shipping",
            },
            "CustomerReference": {
                "type": StringOrNothingType,
                "display_name": "Customer reference",
                "short_desc": "Customer reference",
                "desc": "Customer's reference number or PO number",
            },
            "Comments": {
                "type": StringOrNothingType,
                "display_name": "Comments",
                "short_desc": "Comments",
                "desc": "External comments for this sale",
            },
            "InternalComments": {
                "type": StringOrNothingType,
                "display_name": "Internal comments",
                "short_desc": "Internal comments",
                "desc": "Internal notes not visible to customer. Cin7 Core has no such field, so they are not sent",
            },
            "Carrier": {
                "type": StringOrNothingType,
                "display_name": "Carrier",
                "short_desc": "Shipping carrier",
                "desc": "The shipping carrier for this sale",
            },
            "SalesRepresentative": {
                "type": StringOrNothingType,
                "display_name": "Sales representative",
                "short_desc": "Sales rep",
                "desc": "The sales representative for this sale",
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreOrderLineDataType(), True),
                "display_name": "Lines",
                "short_desc": "Line items",
                "desc": "The line items for this sale, if its order has no products and charges yet. Otherwise the "
                    "step ends with an error and changes nothing: change the order in Cin7 Core",
            },
            "AdditionalCharges": {
                "type": new ListDataType("AdditionalCharges", new Cin7CoreAdditionalChargeDataType(), True),
                "display_name": "Additional charges",
                "short_desc": "Additional charges",
                "desc": "Additional charges for this sale, if its order has no products and charges yet. Otherwise "
                    "the step ends with an error and changes nothing: change the order in Cin7 Core",
            },
        };
    }

    public {
        #! The fields of the form, which marks the required fields of a line
        const FormFields = Fields + {
            "Lines": Fields.Lines + {
                "type": new ListDataType("Lines", new Cin7CoreOrderLineDataType(True), True),
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreUpdateSaleRequestDataType") {
        addQoreFields(Fields);
    }
}

} # namespace Cin7CoreDataProvider
