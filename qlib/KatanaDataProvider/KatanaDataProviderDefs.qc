# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KatanaDataProviderDefs.qc defines constants and definitions for the KatanaDataProvider module

/*  KatanaDataProviderDefs.qc Copyright (C) 2026 Qore Technologies, s.r.o.

    MIT License - see COPYING for details
*/

#! Contains all public definitions in the KatanaDataProvider module
public namespace KatanaDataProvider {
    #! Application name constant
    public const AppName = "Katana";

    #! Default page size for list operations
    public const DefaultPageSize = 50;

    #! Maximum page size for list operations
    public const MaxPageSize = 250;

    #! Default polling interval in seconds
    public const DefaultPollInterval = 120;

    #! Minimum polling interval in seconds
    public const MinPollInterval = 60;

    #! Maximum number of retries for rate-limited or transient error requests
    public const MaxRetries = 3;

    #! Set of retriable socket errors
    public const RetrySet = {
        "SOCKET-CONNECT-ERROR": True,
        "SOCKET-SSL-ERROR": True,
        "SOCKET-CLOSED": True,
        "SOCKET-TIMEOUT": True,
    };

    # --- Names of the events that Katana also has as webhook events ---
    public const EVENT_SO_CREATED = "sales-order-created";
    public const EVENT_SO_UPDATED = "sales-order-updated";
    public const EVENT_SO_DELETED = "sales-order-deleted";
    public const EVENT_SO_PACKED = "sales-order-packed";
    public const EVENT_SO_DELIVERED = "sales-order-delivered";
    public const EVENT_PO_CREATED = "purchase-order-created";
    public const EVENT_PO_UPDATED = "purchase-order-updated";
    public const EVENT_PO_DELETED = "purchase-order-deleted";
    public const EVENT_PO_PARTIAL = "purchase-order-partially-received";
    public const EVENT_PO_RECEIVED = "purchase-order-received";
    public const EVENT_POR_CREATED = "purchase-order-row-created";
    public const EVENT_POR_UPDATED = "purchase-order-row-updated";
    public const EVENT_POR_DELETED = "purchase-order-row-deleted";
    public const EVENT_POR_RECEIVED = "purchase-order-row-received";

    # --- Polling event names ---
    public const EVENT_NEW_PRODUCTS = "watch-new-products";
    public const EVENT_UPD_PRODUCTS = "watch-updated-products";
    public const EVENT_NEW_MATERIALS = "watch-new-materials";
    public const EVENT_UPD_MATERIALS = "watch-updated-materials";
    public const EVENT_NEW_MOS = "watch-new-manufacturing-orders";
    public const EVENT_UPD_MOS = "watch-updated-manufacturing-orders";
    public const EVENT_NEW_SOS = "watch-new-sales-orders";
    public const EVENT_UPD_SOS = "watch-updated-sales-orders";
    public const EVENT_NEW_POS = "watch-new-purchase-orders";
    public const EVENT_UPD_POS = "watch-updated-purchase-orders";
    public const EVENT_NEW_CUSTOMERS = "watch-new-customers";
    public const EVENT_UPD_CUSTOMERS = "watch-updated-customers";
    public const EVENT_NEW_SUPPLIERS = "watch-new-suppliers";
    public const EVENT_UPD_SUPPLIERS = "watch-updated-suppliers";
    public const EVENT_INV_UPDATED = "watch-inventory-updated";
    public const EVENT_NEW_STOCK_ADJ = "watch-new-stock-adjustments";

    # --- Allowed values ---
    public const MoStatusCreateAllowed = (
        <AllowedValueInfo>{"value": "NOT_STARTED", "display_name": "Not started"},
    );
    public const MoStatusUpdateAllowed = (
        <AllowedValueInfo>{"value": "NOT_STARTED", "display_name": "Not started"},
        <AllowedValueInfo>{"value": "IN_PROGRESS", "display_name": "In progress"},
        <AllowedValueInfo>{"value": "BLOCKED", "display_name": "Blocked"},
        <AllowedValueInfo>{"value": "DONE", "display_name": "Done"},
    );
    public const SoStatusCreateAllowed = (
        <AllowedValueInfo>{"value": "PENDING", "display_name": "Pending"},
        <AllowedValueInfo>{"value": "NOT_SHIPPED", "display_name": "Not shipped"},
    );
    public const SoStatusUpdateAllowed = (
        <AllowedValueInfo>{"value": "NOT_SHIPPED", "display_name": "Not shipped"},
        <AllowedValueInfo>{"value": "PACKED", "display_name": "Packed"},
        <AllowedValueInfo>{"value": "DELIVERED", "display_name": "Delivered"},
        <AllowedValueInfo>{"value": "CANCELLED", "display_name": "Cancelled"},
    );
    public const PoStatusCreateAllowed = (
        <AllowedValueInfo>{"value": "NOT_RECEIVED", "display_name": "Not received"},
    );
    public const PoStatusUpdateAllowed = (
        <AllowedValueInfo>{"value": "NOT_RECEIVED", "display_name": "Not received"},
        <AllowedValueInfo>{"value": "PARTIALLY_RECEIVED", "display_name": "Partially received"},
        <AllowedValueInfo>{"value": "RECEIVED", "display_name": "Received"},
    );
    public const PoEntityTypeAllowed = (
        <AllowedValueInfo>{"value": "regular", "display_name": "Regular"},
        <AllowedValueInfo>{"value": "outsourced", "display_name": "Outsourced"},
    );
    public const AddressEntityTypeAllowed = (
        <AllowedValueInfo>{"value": "billing", "display_name": "Billing"},
        <AllowedValueInfo>{"value": "shipping", "display_name": "Shipping"},
    );
    public const SoProductAvailabilityAllowed = (
        <AllowedValueInfo>{"value": "IN_STOCK", "display_name": "In stock"},
        <AllowedValueInfo>{"value": "EXPECTED", "display_name": "Expected"},
        <AllowedValueInfo>{"value": "PICKED", "display_name": "Picked"},
        <AllowedValueInfo>{"value": "NOT_AVAILABLE", "display_name": "Not available"},
        <AllowedValueInfo>{"value": "NOT_APPLICABLE", "display_name": "Not applicable"},
    );
    public const SoIngredientAvailabilityAllowed = (
        <AllowedValueInfo>{"value": "PROCESSED", "display_name": "Processed"},
        <AllowedValueInfo>{"value": "IN_STOCK", "display_name": "In stock"},
        <AllowedValueInfo>{"value": "NOT_AVAILABLE", "display_name": "Not available"},
        <AllowedValueInfo>{"value": "EXPECTED", "display_name": "Expected"},
        <AllowedValueInfo>{"value": "NO_RECIPE", "display_name": "No recipe"},
        <AllowedValueInfo>{"value": "NOT_APPLICABLE", "display_name": "Not applicable"},
    );
    public const SoProductionStatusAllowed = (
        <AllowedValueInfo>{"value": "NOT_STARTED", "display_name": "Not started"},
        <AllowedValueInfo>{"value": "NONE", "display_name": "None"},
        <AllowedValueInfo>{"value": "NOT_APPLICABLE", "display_name": "Not applicable"},
        <AllowedValueInfo>{"value": "IN_PROGRESS", "display_name": "In progress"},
        <AllowedValueInfo>{"value": "BLOCKED", "display_name": "Blocked"},
        <AllowedValueInfo>{"value": "DONE", "display_name": "Done"},
    );
    public const WebhookEventAllowed = (
        <AllowedValueInfo>{"value": "sales_order.created", "display_name": "Sales order created"},
        <AllowedValueInfo>{"value": "sales_order.packed", "display_name": "Sales order packed"},
        <AllowedValueInfo>{"value": "sales_order.delivered", "display_name": "Sales order delivered"},
        <AllowedValueInfo>{"value": "sales_order.updated", "display_name": "Sales order updated"},
        <AllowedValueInfo>{"value": "sales_order.deleted", "display_name": "Sales order deleted"},
        <AllowedValueInfo>{"value": "sales_order.availability_updated", "display_name": "Sales order availability updated"},
        <AllowedValueInfo>{"value": "purchase_order.created", "display_name": "Purchase order created"},
        <AllowedValueInfo>{"value": "purchase_order.updated", "display_name": "Purchase order updated"},
        <AllowedValueInfo>{"value": "purchase_order.deleted", "display_name": "Purchase order deleted"},
        <AllowedValueInfo>{"value": "purchase_order.partially_received", "display_name": "Purchase order partially received"},
        <AllowedValueInfo>{"value": "purchase_order.received", "display_name": "Purchase order received"},
        <AllowedValueInfo>{"value": "purchase_order_row.created", "display_name": "Purchase order row created"},
        <AllowedValueInfo>{"value": "purchase_order_row.received", "display_name": "Purchase order row received"},
        <AllowedValueInfo>{"value": "purchase_order_row.updated", "display_name": "Purchase order row updated"},
        <AllowedValueInfo>{"value": "purchase_order_row.deleted", "display_name": "Purchase order row deleted"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order.created", "display_name": "Outsourced purchase order created"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order.updated", "display_name": "Outsourced purchase order updated"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order.deleted", "display_name": "Outsourced purchase order deleted"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order.received", "display_name": "Outsourced purchase order received"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_row.created", "display_name": "Outsourced purchase order row created"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_row.updated", "display_name": "Outsourced purchase order row updated"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_row.deleted", "display_name": "Outsourced purchase order row deleted"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_row.received", "display_name": "Outsourced purchase order row received"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_recipe_row.created", "display_name": "Outsourced PO recipe row created"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_recipe_row.updated", "display_name": "Outsourced PO recipe row updated"},
        <AllowedValueInfo>{"value": "outsourced_purchase_order_recipe_row.deleted", "display_name": "Outsourced PO recipe row deleted"},
        <AllowedValueInfo>{"value": "manufacturing_order.created", "display_name": "Manufacturing order created"},
        <AllowedValueInfo>{"value": "manufacturing_order.updated", "display_name": "Manufacturing order updated"},
        <AllowedValueInfo>{"value": "manufacturing_order.deleted", "display_name": "Manufacturing order deleted"},
        <AllowedValueInfo>{"value": "manufacturing_order.in_progress", "display_name": "Manufacturing order in progress"},
        <AllowedValueInfo>{"value": "manufacturing_order.blocked", "display_name": "Manufacturing order blocked"},
        <AllowedValueInfo>{"value": "manufacturing_order.done", "display_name": "Manufacturing order done"},
        <AllowedValueInfo>{"value": "manufacturing_order_recipe_row.created", "display_name": "MO recipe row created"},
        <AllowedValueInfo>{"value": "manufacturing_order_recipe_row.updated", "display_name": "MO recipe row updated"},
        <AllowedValueInfo>{"value": "manufacturing_order_recipe_row.deleted", "display_name": "MO recipe row deleted"},
        <AllowedValueInfo>{"value": "manufacturing_order_recipe_row.ingredients_in_stock", "display_name": "MO recipe row ingredients in stock"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.created", "display_name": "MO operation row created"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.updated", "display_name": "MO operation row updated"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.deleted", "display_name": "MO operation row deleted"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.in_progress", "display_name": "MO operation row in progress"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.paused", "display_name": "MO operation row paused"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.blocked", "display_name": "MO operation row blocked"},
        <AllowedValueInfo>{"value": "manufacturing_order_operation_row.completed", "display_name": "MO operation row completed"},
        <AllowedValueInfo>{"value": "current_inventory.product_updated", "display_name": "Inventory product updated"},
        <AllowedValueInfo>{"value": "current_inventory.material_updated", "display_name": "Inventory material updated"},
        <AllowedValueInfo>{"value": "current_inventory.product_out_of_stock", "display_name": "Inventory product out of stock"},
        <AllowedValueInfo>{"value": "current_inventory.material_out_of_stock", "display_name": "Inventory material out of stock"},
        <AllowedValueInfo>{"value": "product.created", "display_name": "Product created"},
        <AllowedValueInfo>{"value": "product.updated", "display_name": "Product updated"},
        <AllowedValueInfo>{"value": "product.deleted", "display_name": "Product deleted"},
        <AllowedValueInfo>{"value": "material.created", "display_name": "Material created"},
        <AllowedValueInfo>{"value": "material.updated", "display_name": "Material updated"},
        <AllowedValueInfo>{"value": "material.deleted", "display_name": "Material deleted"},
        <AllowedValueInfo>{"value": "variant.created", "display_name": "Variant created"},
        <AllowedValueInfo>{"value": "variant.updated", "display_name": "Variant updated"},
        <AllowedValueInfo>{"value": "variant.deleted", "display_name": "Variant deleted"},
        <AllowedValueInfo>{"value": "product_recipe_row.created", "display_name": "Product recipe row created"},
        <AllowedValueInfo>{"value": "product_recipe_row.updated", "display_name": "Product recipe row updated"},
        <AllowedValueInfo>{"value": "product_recipe_row.deleted", "display_name": "Product recipe row deleted"},
    );

    #! Common DPAT_FIND action options shared across list-* actions
    public const CommonListActionOptions = {
        "limit": <ActionOptionInfo>{
            "display_name": "Limit",
            "short_desc": "Maximum number of records to return per page",
            "type": AbstractDataProviderTypeMap."*int",
            "desc": "Maximum number of records to return per page (max `250`)",
            "preselected": True,
        },
        "page": <ActionOptionInfo>{
            "display_name": "Page",
            "short_desc": "Page number (1-based)",
            "type": AbstractDataProviderTypeMap."*int",
            "desc": "Page number for pagination (1-based)",
        },
        "ids": <ActionOptionInfo>{
            "display_name": "IDs",
            "short_desc": "Filter by a list of IDs",
            "type": AbstractDataProviderTypeMap."*softlist",
            "desc": "Filter results to only the records with the given integer IDs",
        },
        "created_at_min": <ActionOptionInfo>{
            "display_name": "Created at (min)",
            "short_desc": "Only return records created on/after this timestamp",
            "type": AbstractDataProviderTypeMap."*date",
            "desc": "Only return records created on or after this timestamp "
                "(ISO 8601, e.g. `2026-04-09T16:58:14Z`); a time without a time zone is in the server's time zone",
        },
        "created_at_max": <ActionOptionInfo>{
            "display_name": "Created at (max)",
            "short_desc": "Only return records created on/before this timestamp",
            "type": AbstractDataProviderTypeMap."*date",
            "desc": "Only return records created on or before this timestamp; "
                "a time without a time zone is in the server's time zone",
        },
        "updated_at_min": <ActionOptionInfo>{
            "display_name": "Updated at (min)",
            "short_desc": "Only return records updated on/after this timestamp",
            "type": AbstractDataProviderTypeMap."*date",
            "desc": "Only return records updated on or after this timestamp; "
                "a time without a time zone is in the server's time zone",
        },
        "updated_at_max": <ActionOptionInfo>{
            "display_name": "Updated at (max)",
            "short_desc": "Only return records updated on/before this timestamp",
            "type": AbstractDataProviderTypeMap."*date",
            "desc": "Only return records updated on or before this timestamp; "
                "a time without a time zone is in the server's time zone",
        },
        "include_deleted": <ActionOptionInfo>{
            "display_name": "Include deleted",
            "short_desc": "Include soft-deleted records in the response",
            "type": AbstractDataProviderTypeMap."*bool",
            "desc": "If `True`, includes soft-deleted records in the response",
        },
    };

    #! Katana logo in SVG format (loaded from file)
    public const KatanaLogo = File::readTextFile(get_script_dir() + "/katana-logo.svg");
}
