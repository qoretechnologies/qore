# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact07OrderResponseTypes.qc Transport-neutral EDI ORDRSP types and DataProvider schemas

/*  Edifact07OrderResponseTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! Default and hard-cap output byte limits for ready EDI writers
    public const DefaultMaxOutputBytes = 10 * 1024 * 1024;
    public const HardMaxOutputBytes = 50 * 1024 * 1024;

    #! Normalized order response header status (EDIFACT ORDRSP BGM DE 1225)
    public enum EdiOrderResponseStatus : string {
        #! Order accepted without amendment (EDIFACT 29)
        Accepted = "accepted",
        #! Order accepted with amendments (EDIFACT 4)
        AcceptedWithChanges = "accepted_with_changes",
        #! Order not accepted / rejected (EDIFACT 27)
        Rejected = "rejected",
    }

    #! Normalized order response line status (EDIFACT ORDRSP LIN DE 1229)
    public enum EdiOrderResponseLineStatus : string {
        #! Line accepted without amendment (EDIFACT 5)
        Accepted = "accepted",
        #! Line changed / amended (EDIFACT 3)
        Changed = "changed",
        #! Line not accepted / rejected (EDIFACT 7)
        Rejected = "rejected",
    }

    #! Transport-neutral order response line item
    public hashdecl EdiOrderResponseLine {
        #! Line item number matching the purchase order, unique within the response (LIN 1082)
        string line_number;
        #! Global Trade Item Number / EAN (LIN C212)
        *string gtin;
        #! Supplier article number (PIA with SA)
        *string supplier_sku;
        #! Buyer article number (PIA with BP)
        *string buyer_sku;
        #! Normalized line outcome ("accepted", "changed", or "rejected")
        string line_status;
        #! Original ordered quantity, non-negative (QTY+21)
        *number quantity_ordered;
        #! Confirmed quantity, non-negative; must be 0 when line_status is "rejected" (QTY+113)
        number quantity_confirmed;
        #! Backordered quantity, non-negative (QTY+83)
        *number quantity_backordered;
        #! Normalized unit of measure (defaults to "piece")
        string unit_of_measure = EdiUnitOfMeasure::Piece;
        #! Optional explicit wire unit code overriding unit_of_measure
        *string raw_unit_of_measure;
        #! Confirmed unit price, non-negative (PRI C509/5118)
        *number unit_price;
        #! Normalized price basis ("net" for AAA, "gross" for AAB)
        *string price_basis;
        #! Normalized unit of measure for unit_price (PRI C509/6411)
        *string price_unit;
        #! Confirmed line monetary amount, non-negative (MOA+203)
        *number line_amount;
        #! Confirmed delivery date for this line (DTM+69)
        *date confirmed_delivery_date;
        #! Optional free-text reason for change or rejection (FTX+AAI)
        *string reason;
    }

    #! Transport-neutral order response record (written as GS1 EANCOM 2002 S3 ORDRSP:D:01B:UN:EAN009)
    public hashdecl EdiOrderResponse {
        #! Supplier order response document number (BGM C106/1004; strictly separate from order_number)
        string response_number;
        #! Buyer purchase order number being answered (RFF+ON)
        string order_number;
        #! Normalized response status ("accepted", "accepted_with_changes", or "rejected")
        string response_status;
        #! Response issue date (DTM+137)
        *date response_date;
        #! Header-level confirmed delivery date (DTM+69)
        *date confirmed_delivery_date;
        #! ISO 4217 3-letter currency code (CUX+2:<ccy>:9)
        *string currency;
        #! Buyer trading party (NAD+BY, required)
        hash<EdiParty> buyer;
        #! Supplier trading party (NAD+SU, required)
        hash<EdiParty> supplier;
        #! Optional delivery party (NAD+DP)
        *hash<EdiParty> ship_to;
        #! Optional header-level free-text notes (FTX+ZZZ)
        *list<string> notes;
        #! Non-empty list of response lines (at least one line required)
        list<hash<EdiOrderResponseLine>> lines;
        #! Optional interchange metadata (sender/recipient/control_reference/message_reference/test_indicator)
        *hash<EdiInterchangeMeta> interchange;
    }

    #! Resource limits for ready EDI writers
    public hashdecl EdifactWriteLimits {
        #! Maximum encoded output size in bytes (default 10 MiB, hard cap 50 MiB)
        int max_output_bytes = DefaultMaxOutputBytes;
        #! Maximum number of messages per interchange (default 5,000, hard cap 50,000)
        int max_messages = DefaultMaxMessages;
        #! Maximum number of lines per message (default 10,000, hard cap 100,000)
        int max_lines_per_message = DefaultMaxLinesPerMessage;
    }

    #! DataProvider type describing an EdiOrderResponseLine record
    public class EdiOrderResponseLineDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "line_number": {
                    "display_name": "Line number",
                    "short_desc": "Unique line item number within the response",
                    "desc": "Line item identifier matching the purchase order (`LIN` element 1), unique within "
                        "the response",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "gtin": {
                    "display_name": "GTIN",
                    "short_desc": "Global Trade Item Number",
                    "desc": "GS1 GTIN / EAN item identifier emitted in `LIN` C212 (`SRV`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "supplier_sku": {
                    "display_name": "Supplier SKU",
                    "short_desc": "Supplier article number",
                    "desc": "Supplier-assigned article number emitted in `PIA` (`SA`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "buyer_sku": {
                    "display_name": "Buyer SKU",
                    "short_desc": "Buyer article number",
                    "desc": "Buyer-assigned article number emitted in `PIA` (`BP`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "line_status": {
                    "display_name": "Line status",
                    "short_desc": "Outcome for this order line",
                    "desc": "Normalized line response outcome (`accepted` -> `5`, `changed` -> `3`, `rejected` -> `7`)",
                    "type": AbstractDataProviderTypeMap."string",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseLineStatus::Accepted,
                            "display_name": "Accepted",
                            "desc": "Line accepted without amendment (`LIN` action code `5`)",
                        },
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseLineStatus::Changed,
                            "display_name": "Changed",
                            "desc": "Line accepted with amendments (`LIN` action code `3`)",
                        },
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseLineStatus::Rejected,
                            "display_name": "Rejected",
                            "desc": "Line rejected (`LIN` action code `7`; requires `quantity_confirmed` = 0)",
                        },
                    ),
                },
                "quantity_ordered": {
                    "display_name": "Quantity ordered",
                    "short_desc": "Original ordered quantity",
                    "desc": "Optional original ordered quantity emitted in `QTY+21` (must be non-negative)",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "quantity_confirmed": {
                    "display_name": "Quantity confirmed",
                    "short_desc": "Confirmed quantity for the line",
                    "desc": "Non-negative confirmed quantity emitted in `QTY+113`; must be `0` when `line_status` "
                        "is `rejected`",
                    "type": AbstractDataProviderTypeMap."number",
                },
                "quantity_backordered": {
                    "display_name": "Quantity backordered",
                    "short_desc": "Backordered quantity for the line",
                    "desc": "Optional non-negative backordered quantity emitted in `QTY+83`",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "unit_of_measure": {
                    "display_name": "Unit of measure",
                    "short_desc": "Normalized unit of measure",
                    "desc": "Normalized unit of measure (`piece`, `case`, `box`, `pallet`, `kilogram`, `gram`, "
                        "`litre`, `metre`, or `other`); defaults to `piece`",
                    "type": AbstractDataProviderTypeMap."*string",
                    "default_value": EdiUnitOfMeasure::Piece,
                },
                "raw_unit_of_measure": {
                    "display_name": "Raw unit of measure",
                    "short_desc": "Explicit wire unit code for QTY",
                    "desc": "Optional explicit wire unit code (1-3 alphanumeric chars) overriding `unit_of_measure`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "unit_price": {
                    "display_name": "Unit price",
                    "short_desc": "Confirmed unit price",
                    "desc": "Optional non-negative confirmed unit price emitted in `PRI` C509/5118",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "price_basis": {
                    "display_name": "Price basis",
                    "short_desc": "Normalized net or gross price basis",
                    "desc": "Normalized price basis (`net` -> `AAA`, `gross` -> `AAB`); defaults to `net` when "
                        "`unit_price` is supplied",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "price_unit": {
                    "display_name": "Price unit",
                    "short_desc": "Normalized unit of measure for unit_price",
                    "desc": "Optional normalized unit of measure emitted in `PRI` C509/6411",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "line_amount": {
                    "display_name": "Line amount",
                    "short_desc": "Confirmed monetary amount for the line",
                    "desc": "Optional non-negative line item monetary amount emitted in `MOA+203`",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "confirmed_delivery_date": {
                    "display_name": "Confirmed delivery date",
                    "short_desc": "Line-level confirmed delivery date",
                    "desc": "Optional line-level promised delivery date emitted in `DTM+69` (format `102`)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "reason": {
                    "display_name": "Reason",
                    "short_desc": "Free-text reason for change or rejection",
                    "desc": "Optional free-text explanation emitted in line-level `FTX+AAI` (maximum 350 characters)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
            };
        }

        constructor() : HashDataType("EdiOrderResponseLine") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiOrderResponse record
    public class EdiOrderResponseDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "response_number": {
                    "display_name": "Response number",
                    "short_desc": "Supplier order response document number",
                    "desc": "Required supplier document number emitted in `BGM` C106/1004, kept separate from "
                        "`order_number`",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "order_number": {
                    "display_name": "Order number",
                    "short_desc": "Buyer purchase order number being answered",
                    "desc": "Required buyer purchase order number emitted in `RFF+ON`",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "response_status": {
                    "display_name": "Response status",
                    "short_desc": "Overall order response status",
                    "desc": "Overall response status (`accepted` -> `29`, `accepted_with_changes` -> `4`, "
                        "`rejected` -> `27`), validated for coherence against line statuses",
                    "type": AbstractDataProviderTypeMap."string",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseStatus::Accepted,
                            "display_name": "Accepted",
                            "desc": "All lines accepted without amendment (`BGM` function code `29`)",
                        },
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseStatus::AcceptedWithChanges,
                            "display_name": "Accepted with changes",
                            "desc": "Order accepted with line or header amendments (`BGM` function code `4`)",
                        },
                        <AllowedValueInfo>{
                            "value": EdiOrderResponseStatus::Rejected,
                            "display_name": "Rejected",
                            "desc": "Order and all lines rejected (`BGM` function code `27`)",
                        },
                    ),
                },
                "response_date": {
                    "display_name": "Response date",
                    "short_desc": "Order response issue date",
                    "desc": "Optional response issue date emitted in header `DTM+137` (format `102`)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "confirmed_delivery_date": {
                    "display_name": "Confirmed delivery date",
                    "short_desc": "Header-level confirmed delivery date",
                    "desc": "Optional header-level promised delivery date emitted in `DTM+69` (format `102`)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "currency": {
                    "display_name": "Currency",
                    "short_desc": "ISO 4217 currency code",
                    "desc": "Optional three-letter ISO 4217 currency code emitted in `CUX+2:<ccy>:9`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "buyer": {
                    "display_name": "Buyer",
                    "short_desc": "Buyer trading party",
                    "desc": "Required buyer trading party emitted in `NAD+BY`",
                    "type": new EdiPartyDataType(),
                },
                "supplier": {
                    "display_name": "Supplier",
                    "short_desc": "Supplier trading party",
                    "desc": "Required supplier trading party emitted in `NAD+SU`",
                    "type": new EdiPartyDataType(),
                },
                "ship_to": {
                    "display_name": "Ship to",
                    "short_desc": "Delivery destination party",
                    "desc": "Optional delivery destination party emitted in `NAD+DP`",
                    "type": new EdiPartyDataType(AutoHashOrNothingType),
                },
                "notes": {
                    "display_name": "Notes",
                    "short_desc": "Header-level free-text notes",
                    "desc": "Optional list of header-level free-text notes emitted in `FTX+ZZZ`",
                    "type": AbstractDataProviderTypeMap."*list",
                },
                "lines": {
                    "display_name": "Response lines",
                    "short_desc": "Line items in the order response",
                    "desc": "Non-empty list of order response lines emitted as `LIN` segment groups",
                    "type": new ListDataType("EdiOrderResponseLineList", new EdiOrderResponseLineDataType()),
                },
                "interchange": {
                    "display_name": "Interchange metadata",
                    "short_desc": "Optional interchange envelope metadata",
                    "desc": "Optional envelope metadata (`sender_id`, `recipient_id`, `control_reference`, "
                        "`message_reference`, `test_indicator`, `standard`)",
                    "type": new EdiInterchangeMetaDataType(AutoHashOrNothingType),
                },
            };
        }

        constructor() : HashDataType("EdiOrderResponse") {
            addQoreFields(Fields);
        }
    }

    #! Singleton DataProvider type for EdiOrderResponse
    public const EdiOrderResponseRecordType = new EdiOrderResponseDataType();

    #! DataProvider type describing EdifactWriteLimits options
    public class EdifactWriteLimitsDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "max_output_bytes": {
                    "display_name": "Maximum output bytes",
                    "short_desc": "Maximum encoded output size in bytes",
                    "desc": "Maximum encoded output size in bytes enforced before writing to any sink (default "
                        "10 MiB, hard cap 50 MiB)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_messages": {
                    "display_name": "Maximum messages",
                    "short_desc": "Maximum messages per interchange",
                    "desc": "Maximum number of messages allowed in one generated interchange (default 5,000, "
                        "hard cap 50,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_lines_per_message": {
                    "display_name": "Maximum lines per message",
                    "short_desc": "Maximum lines per message",
                    "desc": "Maximum number of `LIN` line items allowed in a single generated message (default "
                        "10,000, hard cap 100,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
            };
        }

        constructor() : HashDataType(AutoHashOrNothingType, "EdifactWriteLimits") {
            addQoreFields(Fields);
        }
    }

    #! Singleton DataProvider type for EdifactWriteLimits
    public const EdifactWriteLimitsOptionType = new EdifactWriteLimitsDataType();
}
