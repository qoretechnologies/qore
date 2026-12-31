# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact04OrderTypes.qc Transport-neutral EDI business types and DataProvider schemas

/*  Edifact04OrderTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! Supported profile identifier for ready EDI actions in v1
    public const Eancom2002S3D01BProfile = "EANCOM-2002-S3-D01B";

    #! Default and hard-cap limits for ready EDI actions
    public const DefaultMaxInputBytes = 10 * 1024 * 1024;
    public const HardMaxInputBytes = 50 * 1024 * 1024;
    public const DefaultMaxSegmentBytes = 64 * 1024;
    public const HardMaxSegmentBytes = 1024 * 1024;
    public const DefaultMaxSegments = 50000;
    public const HardMaxSegments = 500000;
    public const DefaultMaxMessages = 5000;
    public const HardMaxMessages = 50000;
    public const DefaultMaxLinesPerMessage = 10000;
    public const HardMaxLinesPerMessage = 100000;
    public const DefaultMaxDecodedElements = 200000;
    public const HardMaxDecodedElements = 500000;

    #! Normalized purchase order document type
    public enum EdiOrderDocumentType : string {
        #! Standard purchase order (EDIFACT BGM 220)
        Standard = "standard",
        #! Blanket purchase order (EDIFACT BGM 221)
        Blanket = "blanket",
        #! Consignment purchase order (EDIFACT BGM 227)
        Consignment = "consignment",
        #! Other order document type (raw code preserved in raw_document_type)
        Other = "other",
    }

    #! Normalized unit of measure
    public enum EdiUnitOfMeasure : string {
        #! Piece or each (EDIFACT PCE / EA, or absent QTY unit per GS1 EANCOM)
        Piece = "piece",
        #! Case (EDIFACT CS / CA)
        Case = "case",
        #! Box (EDIFACT BX)
        Box = "box",
        #! Pallet (EDIFACT PF / PL)
        Pallet = "pallet",
        #! Kilogram (EDIFACT KGM / KG)
        Kilogram = "kilogram",
        #! Gram (EDIFACT GRM / GR)
        Gram = "gram",
        #! Litre (EDIFACT LTR)
        Litre = "litre",
        #! Metre (EDIFACT MTR)
        Metre = "metre",
        #! Other unit of measure (raw code preserved in raw_unit_of_measure)
        Other = "other",
    }

    #! Normalized price basis
    public enum EdiPriceBasis : string {
        #! Net price (EDIFACT PRI AAA)
        Net = "net",
        #! Gross price (EDIFACT PRI AAB)
        Gross = "gross",
    }

    #! Transport-neutral interchange envelope metadata
    public hashdecl EdiInterchangeMeta {
        #! Interchange sender identifier (UNB S002/0004)
        string sender_id;
        #! Interchange sender identification qualifier (UNB S002/0007)
        *string sender_qualifier;
        #! Interchange recipient identifier (UNB S003/0010)
        string recipient_id;
        #! Interchange recipient identification qualifier (UNB S003/0007)
        *string recipient_qualifier;
        #! Interchange control reference (UNB 0020)
        string control_reference;
        #! Preparation date and time (UNB S004)
        *date prepared_at;
        #! True when UNB DE 0035 is "1" (test interchange)
        bool test_indicator = False;
        #! Message reference number (UNH 0062)
        string message_reference;
        #! Profile identifier (always EANCOM-2002-S3-D01B in v1)
        string standard = Eancom2002S3D01BProfile;
    }

    #! Transport-neutral trading party
    public hashdecl EdiParty {
        #! Party identifier (e.g. GLN from NAD C082/3039)
        string id;
        #! Party identifier qualifier (e.g. "9" for GS1 GLN from NAD C082/3055)
        *string id_qualifier;
        #! Party name (NAD C080)
        *string name;
        #! Street address (NAD C059)
        *string street;
        #! City name (NAD 3164)
        *string city;
        #! Postal code (NAD 3251)
        *string postal_code;
        #! ISO 3166-1 alpha-2 country code (NAD 3207)
        *string country_code;
    }

    #! Transport-neutral business reference
    public hashdecl EdiReference {
        #! Reference qualifier code (e.g. "ON", "CT", "DQ")
        string qualifier;
        #! Reference identifier value
        string value;
    }

    #! Transport-neutral purchase order line item
    public hashdecl EdiOrderLine {
        #! Line item number, unique within the order (LIN 1082)
        string line_number;
        #! Global Trade Item Number / EAN (LIN C212 or PIA with SRV/EN)
        *string gtin;
        #! Supplier article number (PIA with SA)
        *string supplier_sku;
        #! Buyer article number (PIA with BP)
        *string buyer_sku;
        #! Item description text (IMD C273)
        *string description;
        #! Ordered quantity, strictly positive (QTY+21)
        number quantity_ordered;
        #! Normalized unit of measure (defaults to "piece" when absent in QTY)
        string unit_of_measure = EdiUnitOfMeasure::Piece;
        #! Original wire unit code when present in QTY
        *string raw_unit_of_measure;
        #! Unit price, non-negative (PRI C509/5118)
        *number unit_price;
        #! Normalized price basis ("net" for AAA, "gross" for AAB)
        *string price_basis;
        #! Normalized unit of measure for unit_price (PRI C509/6411)
        *string price_unit;
        #! Line-level requested delivery date (DTM+2)
        *date requested_delivery_date;
        #! Line-level references in wire order (RFF)
        *list<hash<EdiReference>> references;
        #! Line-level free-text notes in wire order (FTX)
        *list<string> notes;
    }

    #! Transport-neutral purchase order record
    public hashdecl EdiOrder {
        #! Purchase order number (BGM C106/1004)
        string order_number;
        #! Normalized document type ("standard", "blanket", "consignment", "other")
        string document_type = EdiOrderDocumentType::Standard;
        #! Original wire document type code (BGM C002/1001)
        *string raw_document_type;
        #! Order issue date (DTM+137)
        *date order_date;
        #! Requested delivery date (DTM+2)
        *date requested_delivery_date;
        #! Earliest delivery date (DTM+64)
        *date earliest_delivery_date;
        #! Latest delivery date (DTM+63)
        *date latest_delivery_date;
        #! Order currency ISO 4217 code (CUX+2:<ccy>)
        *string currency;
        #! Buyer party (NAD+BY, required)
        hash<EdiParty> buyer;
        #! Supplier party (NAD+SU)
        *hash<EdiParty> supplier;
        #! Delivery party (NAD+DP)
        *hash<EdiParty> ship_to;
        #! Invoice recipient party (NAD+IV)
        *hash<EdiParty> invoice_to;
        #! Header-level references in wire order (RFF)
        *list<hash<EdiReference>> references;
        #! Header-level free-text notes in wire order (FTX)
        *list<string> notes;
        #! Order line items (at least one line required)
        list<hash<EdiOrderLine>> lines;
        #! Interchange and message envelope metadata
        hash<EdiInterchangeMeta> interchange;
    }

    #! Bounded declarative partner qualifier overrides for ready EDI actions
    public hashdecl EdiPartnerProfile {
        #! Overrides for NAD party role qualifiers (keys: "buyer", "supplier", "ship_to", "invoice_to")
        *hash<string, string> party_qualifiers;
        #! Override for default party identifier qualifier (default "9" for GS1 GLN)
        *string party_id_qualifier;
        #! Overrides for item identifier qualifiers (keys: "gtin", "supplier_sku", "buyer_sku")
        *hash<string, string> item_id_qualifiers;
        #! Preferred price qualifier ("AAA" for net or "AAB" for gross)
        *string price_qualifier;
        #! Overrides for DTM date qualifiers
        /** Keys: "order", "requested_delivery", "earliest_delivery", "latest_delivery" */
        *hash<string, string> date_qualifiers;
        #! Overrides for QTY quantity qualifiers (key: "ordered")
        *hash<string, string> quantity_qualifiers;
        #! When True (default), verify CNT+1 against the sum of ordered line quantities when CNT+1 is present
        bool check_quantity_sum = True;
    }

    #! Resource limits for ready EDI parsing
    public hashdecl EdifactReadLimits {
        #! Maximum encoded input size in bytes (default 10 MiB, hard cap 50 MiB)
        int max_input_bytes = DefaultMaxInputBytes;
        #! Maximum single segment size in bytes (default 64 KiB, hard cap 1 MiB)
        int max_segment_bytes = DefaultMaxSegmentBytes;
        #! Maximum number of segments per interchange (default 50,000, hard cap 500,000)
        int max_segments = DefaultMaxSegments;
        #! Maximum number of messages per interchange (default 5,000, hard cap 50,000)
        int max_messages = DefaultMaxMessages;
        #! Maximum number of lines per message (default 10,000, hard cap 100,000)
        int max_lines_per_message = DefaultMaxLinesPerMessage;
        #! Maximum total decoded elements and components per interchange (default 200,000, hard cap 500,000)
        int max_decoded_elements = DefaultMaxDecodedElements;
    }

    #! DataProvider type describing an EdiInterchangeMeta record
    public class EdiInterchangeMetaDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "sender_id": {
                    "display_name": "Sender ID",
                    "short_desc": "Interchange sender identifier",
                    "desc": "Identifier of the trading partner sending the interchange (`UNB` element 2)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "sender_qualifier": {
                    "display_name": "Sender qualifier",
                    "short_desc": "Qualifier for the sender identifier",
                    "desc": "Code list qualifier for the interchange sender identifier (for example `14` for GS1 GLN)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "recipient_id": {
                    "display_name": "Recipient ID",
                    "short_desc": "Interchange recipient identifier",
                    "desc": "Identifier of the trading partner receiving the interchange (`UNB` element 3)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "recipient_qualifier": {
                    "display_name": "Recipient qualifier",
                    "short_desc": "Qualifier for the recipient identifier",
                    "desc": "Code list qualifier for the interchange recipient identifier (for example `14` "
                        "for GS1 GLN)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "control_reference": {
                    "display_name": "Control reference",
                    "short_desc": "Interchange control reference number",
                    "desc": "Unique control reference matching `UNB` element 5 and `UNZ` element 2",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "prepared_at": {
                    "display_name": "Prepared at",
                    "short_desc": "Interchange preparation timestamp",
                    "desc": "Date and time when the interchange was prepared (`UNB` element 4)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "test_indicator": {
                    "display_name": "Test indicator",
                    "short_desc": "Whether the interchange is marked as a test",
                    "desc": "Set to `True` when `UNB` element 11 (DE 0035) is `1` and `accept_test` is enabled",
                    "type": AbstractDataProviderTypeMap."bool",
                },
                "message_reference": {
                    "display_name": "Message reference",
                    "short_desc": "Message reference number within the interchange",
                    "desc": "Unique message reference matching `UNH` element 1 and `UNT` element 2",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "standard": {
                    "display_name": "Standard profile",
                    "short_desc": "Validated EDI profile identifier",
                    "desc": "Named EDI profile validated for this message (`EANCOM-2002-S3-D01B`)",
                    "type": AbstractDataProviderTypeMap."string",
                },
            };
        }

        constructor(*Type base_type) : HashDataType(base_type ?? AutoHashType, "EdiInterchangeMeta") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiParty record
    public class EdiPartyDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "id": {
                    "display_name": "Party ID",
                    "short_desc": "Trading partner identifier",
                    "desc": "Primary party identifier such as a GS1 Global Location Number (`NAD` C082/3039)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "id_qualifier": {
                    "display_name": "Party ID qualifier",
                    "short_desc": "Code list qualifier for the party identifier",
                    "desc": "Code list agency qualifier for the party identifier (for example `9` for GS1 GLN)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "name": {
                    "display_name": "Party name",
                    "short_desc": "Trading partner name",
                    "desc": "Full name of the trading party assembled from `NAD` C080 components",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "street": {
                    "display_name": "Street",
                    "short_desc": "Street address of the trading party",
                    "desc": "Street address lines assembled from `NAD` C059 components",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "city": {
                    "display_name": "City",
                    "short_desc": "City name of the trading party",
                    "desc": "City name from `NAD` element 6 (DE 3164)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "postal_code": {
                    "display_name": "Postal code",
                    "short_desc": "Postal code of the trading party",
                    "desc": "Postal identification code from `NAD` element 8 (DE 3251)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "country_code": {
                    "display_name": "Country code",
                    "short_desc": "Two-letter country code of the trading party",
                    "desc": "ISO 3166-1 alpha-2 country code from `NAD` element 9 (DE 3207)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
            };
        }

        constructor(*Type base_type) : HashDataType(base_type ?? AutoHashType, "EdiParty") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiReference record
    public class EdiReferenceDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "qualifier": {
                    "display_name": "Qualifier",
                    "short_desc": "Reference qualifier code",
                    "desc": "EDIFACT reference qualifier from `RFF` C506/1153 (for example `ON`, `CT`, or `DQ`)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "value": {
                    "display_name": "Reference value",
                    "short_desc": "Reference identifier value",
                    "desc": "Business reference identifier from `RFF` C506/1154",
                    "type": AbstractDataProviderTypeMap."string",
                },
            };
        }

        constructor() : HashDataType("EdiReference") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiOrderLine record
    public class EdiOrderLineDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "line_number": {
                    "display_name": "Line number",
                    "short_desc": "Unique line item number within the order",
                    "desc": "Line item identifier from `LIN` element 1 (DE 1082), unique within the purchase order",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "gtin": {
                    "display_name": "GTIN",
                    "short_desc": "Global Trade Item Number",
                    "desc": "GS1 GTIN / EAN item identifier from `LIN` C212 or `PIA` (`SRV` / `EN`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "supplier_sku": {
                    "display_name": "Supplier SKU",
                    "short_desc": "Supplier article number",
                    "desc": "Supplier-assigned item identifier from `PIA` (`SA`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "buyer_sku": {
                    "display_name": "Buyer SKU",
                    "short_desc": "Buyer article number",
                    "desc": "Buyer-assigned item identifier from `PIA` (`BP`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "description": {
                    "display_name": "Description",
                    "short_desc": "Item description text",
                    "desc": "Free-text item description assembled from `IMD` C273",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "quantity_ordered": {
                    "display_name": "Quantity ordered",
                    "short_desc": "Ordered quantity for the line",
                    "desc": "Strictly positive ordered quantity parsed from `QTY+21` using the active decimal notation",
                    "type": AbstractDataProviderTypeMap."number",
                },
                "unit_of_measure": {
                    "display_name": "Unit of measure",
                    "short_desc": "Normalized unit of measure",
                    "desc": "Normalized unit of measure (`piece`, `case`, `box`, `pallet`, `kilogram`, `gram`, "
                        "`litre`, `metre`, or `other`); defaults to `piece` when omitted in `QTY`",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "raw_unit_of_measure": {
                    "display_name": "Raw unit of measure",
                    "short_desc": "Original wire unit code from QTY",
                    "desc": "Unmodified unit of measure code from `QTY` C186/6411 when present in the message",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "unit_price": {
                    "display_name": "Unit price",
                    "short_desc": "Line item unit price",
                    "desc": "Non-negative unit price parsed from `PRI` C509/5118 using the active decimal notation",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "price_basis": {
                    "display_name": "Price basis",
                    "short_desc": "Normalized net or gross price basis",
                    "desc": "Normalized price basis (`net` for `PRI+AAA`, `gross` for `PRI+AAB`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "price_unit": {
                    "display_name": "Price unit",
                    "short_desc": "Normalized unit of measure for the unit price",
                    "desc": "Normalized unit of measure corresponding to `PRI` C509/6411 when present",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "requested_delivery_date": {
                    "display_name": "Requested delivery date",
                    "short_desc": "Line-level requested delivery date",
                    "desc": "Line-level requested delivery date parsed from `DTM+2`",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "references": {
                    "display_name": "Line references",
                    "short_desc": "Line-level business references in wire order",
                    "desc": "List of line-level `RFF` references preserving wire order and duplicate qualifiers",
                    "type": new ListDataType("EdiReferenceList", new EdiReferenceDataType(), True),
                },
                "notes": {
                    "display_name": "Line notes",
                    "short_desc": "Line-level free-text notes",
                    "desc": "List of line-level `FTX` free-text notes in wire order",
                    "type": AbstractDataProviderTypeMap."*list",
                },
            };
        }

        constructor() : HashDataType("EdiOrderLine") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiOrder record returned by read-orders and read-orders-data
    public class EdiOrderDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "order_number": {
                    "display_name": "Order number",
                    "short_desc": "Purchase order number",
                    "desc": "Buyer purchase order number from `BGM` C106/1004",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "document_type": {
                    "display_name": "Document type",
                    "short_desc": "Normalized purchase order document type",
                    "desc": "Normalized order type (`standard` for `220`, `blanket` for `221`, `consignment` for "
                        "`227`, or `other`)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "raw_document_type": {
                    "display_name": "Raw document type",
                    "short_desc": "Original wire document type code from BGM",
                    "desc": "Unmodified document name code from `BGM` C002/1001",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "order_date": {
                    "display_name": "Order date",
                    "short_desc": "Purchase order issue date",
                    "desc": "Document issue date parsed from header `DTM+137`",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "requested_delivery_date": {
                    "display_name": "Requested delivery date",
                    "short_desc": "Header-level requested delivery date",
                    "desc": "Requested delivery date parsed from header `DTM+2`",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "earliest_delivery_date": {
                    "display_name": "Earliest delivery date",
                    "short_desc": "Earliest acceptable delivery date",
                    "desc": "Earliest delivery date parsed from header `DTM+64`",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "latest_delivery_date": {
                    "display_name": "Latest delivery date",
                    "short_desc": "Latest acceptable delivery date",
                    "desc": "Latest delivery date parsed from header `DTM+63`",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "currency": {
                    "display_name": "Currency",
                    "short_desc": "ISO 4217 currency code",
                    "desc": "Three-letter ISO 4217 currency code from `CUX+2`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "buyer": {
                    "display_name": "Buyer",
                    "short_desc": "Buyer trading party",
                    "desc": "Required buyer party from `NAD+BY`",
                    "type": new EdiPartyDataType(),
                },
                "supplier": {
                    "display_name": "Supplier",
                    "short_desc": "Supplier trading party",
                    "desc": "Optional supplier party from `NAD+SU`",
                    "type": new EdiPartyDataType(AutoHashOrNothingType),
                },
                "ship_to": {
                    "display_name": "Ship to",
                    "short_desc": "Delivery destination party",
                    "desc": "Optional delivery party from `NAD+DP`",
                    "type": new EdiPartyDataType(AutoHashOrNothingType),
                },
                "invoice_to": {
                    "display_name": "Invoice to",
                    "short_desc": "Invoice recipient party",
                    "desc": "Optional invoice recipient party from `NAD+IV`",
                    "type": new EdiPartyDataType(AutoHashOrNothingType),
                },
                "references": {
                    "display_name": "References",
                    "short_desc": "Header-level business references in wire order",
                    "desc": "List of header-level `RFF` references preserving wire order and duplicate qualifiers",
                    "type": new ListDataType("EdiReferenceList", new EdiReferenceDataType(), True),
                },
                "notes": {
                    "display_name": "Notes",
                    "short_desc": "Header-level free-text notes",
                    "desc": "List of header-level `FTX` free-text notes in wire order",
                    "type": AbstractDataProviderTypeMap."*list",
                },
                "lines": {
                    "display_name": "Order lines",
                    "short_desc": "Line items in the purchase order",
                    "desc": "Non-empty list of purchase order line items parsed from `LIN` segment groups",
                    "type": new ListDataType("EdiOrderLineList", new EdiOrderLineDataType()),
                },
                "interchange": {
                    "display_name": "Interchange metadata",
                    "short_desc": "Interchange and message envelope metadata",
                    "desc": "Envelope metadata extracted from `UNB` and `UNH` for correlation and responses",
                    "type": new EdiInterchangeMetaDataType(),
                },
            };
        }

        constructor() : HashDataType("EdiOrder") {
            addQoreFields(Fields);
        }
    }

    #! Singleton DataProvider type for EdiOrder
    public const EdiOrderRecordType = new EdiOrderDataType();

    #! DataProvider type describing EdiPartnerProfile options
    public class EdiPartnerProfileDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "party_qualifiers": {
                    "display_name": "Party qualifiers",
                    "short_desc": "Custom NAD party role qualifiers",
                    "desc": "Optional map overriding default `NAD` qualifiers for `buyer` (`BY`), `supplier` "
                        "(`SU`), `ship_to` (`DP`), and `invoice_to` (`IV`)",
                    "type": AbstractDataProviderTypeMap."*hash",
                },
                "party_id_qualifier": {
                    "display_name": "Party ID qualifier",
                    "short_desc": "Default party identifier qualifier",
                    "desc": "Optional override for the default party identifier qualifier (`9` for GS1 GLN)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "item_id_qualifiers": {
                    "display_name": "Item ID qualifiers",
                    "short_desc": "Custom item identifier qualifiers",
                    "desc": "Optional map overriding default item identifier qualifiers for `gtin` (`SRV`), "
                        "`supplier_sku` (`SA`), and `buyer_sku` (`BP`)",
                    "type": AbstractDataProviderTypeMap."*hash",
                },
                "price_qualifier": {
                    "display_name": "Price qualifier",
                    "short_desc": "Preferred PRI price qualifier",
                    "desc": "Optional preferred `PRI` qualifier (`AAA` for net price or `AAB` for gross price)",
                    "type": AbstractDataProviderTypeMap."*string",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "AAA",
                            "display_name": "Net price (AAA)",
                            "desc": "Prefer net calculation price (`PRI+AAA`)",
                        },
                        <AllowedValueInfo>{
                            "value": "AAB",
                            "display_name": "Gross price (AAB)",
                            "desc": "Prefer gross calculation price (`PRI+AAB`)",
                        },
                    ),
                },
                "date_qualifiers": {
                    "display_name": "Date qualifiers",
                    "short_desc": "Custom DTM date qualifiers",
                    "desc": "Optional map overriding default `DTM` qualifiers for `order` (`137`), "
                        "`requested_delivery` (`2`), `earliest_delivery` (`64`), and `latest_delivery` (`63`)",
                    "type": AbstractDataProviderTypeMap."*hash",
                },
                "quantity_qualifiers": {
                    "display_name": "Quantity qualifiers",
                    "short_desc": "Custom QTY quantity qualifiers",
                    "desc": "Optional map overriding default `QTY` qualifiers for `ordered` (`21`)",
                    "type": AbstractDataProviderTypeMap."*hash",
                },
                "check_quantity_sum": {
                    "display_name": "Check quantity sum",
                    "short_desc": "Verify CNT+1 against summed line quantities",
                    "desc": "When `True` (default), verify `CNT+1` against the sum of ordered line quantities "
                        "whenever `CNT+1` is present; set to `False` for partners whose orders mix units",
                    "type": AbstractDataProviderTypeMap."*bool",
                    "default_value": True,
                },
            };
        }

        constructor() : HashDataType(AutoHashOrNothingType, "EdiPartnerProfile") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing EdifactReadLimits options
    public class EdifactReadLimitsDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "max_input_bytes": {
                    "display_name": "Maximum input bytes",
                    "short_desc": "Maximum encoded input size in bytes",
                    "desc": "Maximum encoded input size in bytes (default 10 MiB, hard cap 50 MiB)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_segment_bytes": {
                    "display_name": "Maximum segment bytes",
                    "short_desc": "Maximum size of a single segment in bytes",
                    "desc": "Maximum byte length of a single EDIFACT segment (default 64 KiB, hard cap 1 MiB)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_segments": {
                    "display_name": "Maximum segments",
                    "short_desc": "Maximum segments per interchange",
                    "desc": "Maximum number of segments allowed in one interchange (default 50,000, hard cap 500,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_messages": {
                    "display_name": "Maximum messages",
                    "short_desc": "Maximum messages per interchange",
                    "desc": "Maximum number of messages allowed in one interchange (default 5,000, hard cap 50,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_lines_per_message": {
                    "display_name": "Maximum lines per message",
                    "short_desc": "Maximum order lines per message",
                    "desc": "Maximum number of `LIN` line items allowed in a single message (default 10,000, "
                        "hard cap 100,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
                "max_decoded_elements": {
                    "display_name": "Maximum decoded elements",
                    "short_desc": "Maximum total decoded elements and components",
                    "desc": "Maximum total decoded elements and components (including empty repeats) across one "
                        "interchange (default 200,000, hard cap 500,000)",
                    "type": AbstractDataProviderTypeMap."*int",
                },
            };
        }

        constructor() : HashDataType(AutoHashOrNothingType, "EdifactReadLimits") {
            addQoreFields(Fields);
        }
    }

    #! Singleton DataProvider types for ready EDI options
    public const EdiPartnerProfileOptionType = new EdiPartnerProfileDataType();
    public const EdifactReadLimitsOptionType = new EdifactReadLimitsDataType();
}
