# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact09DespatchAdviceTypes.qc Transport-neutral EDI DESADV types and DataProvider schemas

/*  Edifact09DespatchAdviceTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! Transport-neutral shipping package node for hierarchical DESADV packaging (CPS/PAC/MEA/PCI/GIN)
    public hashdecl EdiPackage {
        #! Unique package identifier within the shipment (referenced by child packages and lines)
        string package_id;
        #! Optional parent package_id for nested hierarchies (for example carton inside pallet); must be acyclic
        *string parent_package_id;
        #! Optional 18-digit GS1 Serial Shipping Container Code (PCI+33E + GIN+BJ)
        *string sscc;
        #! Optional UN/ECE Rec 21 package type code (for example "201" pallet or "CT" carton in PAC C202)
        *string package_type;
        #! Optional non-negative gross weight (MEA+PD+AAE)
        *number gross_weight;
        #! Optional normalized weight unit of measure (defaults to "kilogram" -> KGM)
        *string weight_unit;
    }

    #! Transport-neutral despatch advice line item
    public hashdecl EdiDespatchLine {
        #! Line item number, unique within the despatch advice (LIN 1082)
        string line_number;
        #! Global Trade Item Number / EAN (LIN C212 SRV)
        *string gtin;
        #! Supplier article number (PIA SA)
        *string supplier_sku;
        #! Buyer article number (PIA BP)
        *string buyer_sku;
        #! Strictly positive despatched quantity (QTY+12)
        number quantity_despatched;
        #! Normalized unit of measure (defaults to "piece")
        string unit_of_measure = EdiUnitOfMeasure::Piece;
        #! Optional explicit wire unit code overriding unit_of_measure
        *string raw_unit_of_measure;
        #! Optional line-level buyer purchase order reference (RFF+ON)
        *string order_number;
        #! Optional buyer purchase order line number (RFF+ON:<order_number>:<order_line_number>)
        *string order_line_number;
        #! Optional package_id linking this line to a declared EdiPackage
        *string package_id;
        #! Optional lot / batch number (PCI+17 + GIN+BX)
        *string batch_number;
        #! Optional expiry / best-before date (DTM+36 format 102)
        *date expiry_date;
    }

    #! Transport-neutral despatch advice record (written as GS1 EANCOM 2002 S3 DESADV:D:01B:UN:EAN007)
    public hashdecl EdiDespatchAdvice {
        #! Despatch advice / shipment number (BGM+351+<shipment_number>+9)
        string shipment_number;
        #! Despatch date (DTM+137 and DTM+11, required)
        date despatch_date;
        #! Optional estimated delivery date (DTM+17)
        *date estimated_delivery_date;
        #! Optional header-level buyer purchase order reference (RFF+ON)
        *string order_number;
        #! Buyer trading party (NAD+BY, required)
        hash<EdiParty> buyer;
        #! Supplier trading party (NAD+SU, required)
        hash<EdiParty> supplier;
        #! Delivery destination party (NAD+DP, required)
        hash<EdiParty> ship_to;
        #! Optional carrier name or identifier (TDT+20)
        *string carrier;
        #! Optional consignment tracking number (RFF+CN)
        *string tracking_number;
        #! Optional hierarchical shipping packages (CPS/PAC/MEA/PCI/GIN)
        *list<hash<EdiPackage>> packages;
        #! Non-empty list of despatched line items (at least one line required)
        list<hash<EdiDespatchLine>> lines;
        #! Optional interchange metadata (sender/recipient/control_reference/message_reference/test_indicator)
        *hash<EdiInterchangeMeta> interchange;
    }

    #! DataProvider type describing an EdiPackage record
    public class EdiPackageDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "package_id": {
                    "display_name": "Package ID",
                    "short_desc": "Unique package identifier within the shipment",
                    "desc": "Unique package identifier referenced by child packages (`parent_package_id`) and "
                        "despatch lines (`package_id`)",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "parent_package_id": {
                    "display_name": "Parent package ID",
                    "short_desc": "Optional enclosing parent package ID",
                    "desc": "Optional `package_id` of the enclosing parent package in a nested hierarchy (must "
                        "reference a declared package and form no cycles)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "sscc": {
                    "display_name": "SSCC-18",
                    "short_desc": "18-digit GS1 Serial Shipping Container Code",
                    "desc": "Optional 18-digit GS1 SSCC emitted in `PCI+33E` and `GIN+BJ`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "package_type": {
                    "display_name": "Package type",
                    "short_desc": "UN/ECE package type code",
                    "desc": "Optional package type code emitted in `PAC` C202 (for example `201` for Euro pallet "
                        "or `CT` for carton)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "gross_weight": {
                    "display_name": "Gross weight",
                    "short_desc": "Gross weight of the package",
                    "desc": "Optional non-negative package gross weight emitted in `MEA+PD+AAE`",
                    "type": AbstractDataProviderTypeMap."*number",
                },
                "weight_unit": {
                    "display_name": "Weight unit",
                    "short_desc": "Normalized unit of measure for gross weight",
                    "desc": "Optional normalized unit of measure for `gross_weight` (defaults to `kilogram` -> `KGM`)",
                    "type": AbstractDataProviderTypeMap."*string",
                },
            };
        }

        constructor() : HashDataType("EdiPackage") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiDespatchLine record
    public class EdiDespatchLineDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "line_number": {
                    "display_name": "Line number",
                    "short_desc": "Unique line item number within the despatch advice",
                    "desc": "Line item identifier emitted in `LIN` element 1 (DE 1082), unique within the shipment",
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
                "quantity_despatched": {
                    "display_name": "Quantity despatched",
                    "short_desc": "Despatched quantity for the line",
                    "desc": "Strictly positive despatched quantity emitted in `QTY+12`",
                    "type": AbstractDataProviderTypeMap."number",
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
                "order_number": {
                    "display_name": "Order number",
                    "short_desc": "Line-level buyer purchase order number",
                    "desc": "Optional buyer purchase order number emitted in line-level `RFF+ON`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "order_line_number": {
                    "display_name": "Order line number",
                    "short_desc": "Line number in the referenced purchase order",
                    "desc": "Optional line number in the buyer purchase order emitted as component 3 of `RFF+ON`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "package_id": {
                    "display_name": "Package ID",
                    "short_desc": "Declared package containing this line",
                    "desc": "Optional `package_id` matching a package in `packages`; the line is emitted under "
                        "that package's `CPS` group",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "batch_number": {
                    "display_name": "Batch number",
                    "short_desc": "Lot or batch identifier",
                    "desc": "Optional lot or batch identifier emitted in `PCI+17` and `GIN+BX`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "expiry_date": {
                    "display_name": "Expiry date",
                    "short_desc": "Item expiry or best-before date",
                    "desc": "Optional expiry date emitted in `DTM+36` (format `102`)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
            };
        }

        constructor() : HashDataType("EdiDespatchLine") {
            addQoreFields(Fields);
        }
    }

    #! DataProvider type describing an EdiDespatchAdvice record
    public class EdiDespatchAdviceDataType inherits DataProvider::HashDataType {
        public {
            const Fields = {
                "shipment_number": {
                    "display_name": "Shipment number",
                    "short_desc": "Despatch advice document number",
                    "desc": "Required despatch advice / shipment number emitted in `BGM+351`",
                    "type": AbstractDataProviderTypeMap."string",
                },
                "despatch_date": {
                    "display_name": "Despatch date",
                    "short_desc": "Date of despatch",
                    "desc": "Required despatch date emitted in `DTM+137` and `DTM+11` (format `102`)",
                    "type": AbstractDataProviderTypeMap."date",
                },
                "estimated_delivery_date": {
                    "display_name": "Estimated delivery date",
                    "short_desc": "Estimated arrival date at ship-to party",
                    "desc": "Optional estimated delivery date emitted in `DTM+17` (format `102`)",
                    "type": AbstractDataProviderTypeMap."*date",
                },
                "order_number": {
                    "display_name": "Order number",
                    "short_desc": "Header-level buyer purchase order number",
                    "desc": "Optional buyer purchase order number emitted in header `RFF+ON`",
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
                    "desc": "Required delivery destination party emitted in `NAD+DP`",
                    "type": new EdiPartyDataType(),
                },
                "carrier": {
                    "display_name": "Carrier",
                    "short_desc": "Transport carrier name or identifier",
                    "desc": "Optional carrier name or code emitted in `TDT+20`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "tracking_number": {
                    "display_name": "Tracking number",
                    "short_desc": "Consignment tracking reference",
                    "desc": "Optional consignment tracking number emitted in `RFF+CN`",
                    "type": AbstractDataProviderTypeMap."*string",
                },
                "packages": {
                    "display_name": "Packages",
                    "short_desc": "Hierarchical shipping packages",
                    "desc": "Optional list of shipping packages emitted as `CPS`/`PAC`/`MEA`/`PCI`/`GIN` groups",
                    "type": new ListDataType("EdiPackageList", new EdiPackageDataType(), True),
                },
                "lines": {
                    "display_name": "Despatch lines",
                    "short_desc": "Despatched line items",
                    "desc": "Non-empty list of despatched line items emitted as `LIN` segment groups",
                    "type": new ListDataType("EdiDespatchLineList", new EdiDespatchLineDataType()),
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

        constructor() : HashDataType("EdiDespatchAdvice") {
            addQoreFields(Fields);
        }
    }

    #! Singleton DataProvider type for EdiDespatchAdvice
    public const EdiDespatchAdviceRecordType = new EdiDespatchAdviceDataType();
}
