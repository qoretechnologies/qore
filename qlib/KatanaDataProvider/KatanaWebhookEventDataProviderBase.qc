# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KatanaWebhookEventDataProviderBase.qc Base class for Katana native-webhook polling event providers

/*  KatanaWebhookEventDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License - see COPYING for details
*/

#! Contains all public definitions in the KatanaDataProvider module
public namespace KatanaDataProvider {

#! Base class for native Katana webhook-style events implemented via polling.
/** Katana documents webhook event types (sales_order.packed, purchase_order.received, etc.)
    but real-time delivery requires registering a webhook endpoint. For data-provider
    triggers the default fetch polls the list endpoint with \c updated_at_min and
    adds \c status when \c getTargetStatus() supplies a value. Subclasses can
    override \c fetchRecords() to select records by other fields.
*/
public class KatanaWebhookEventDataProviderBase inherits KatanaWatchDataProviderBase {
    #! Creates the object with an async REST client and options
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : KatanaWatchDataProviderBase(rest, options) {
    }

    #! Returns extra fetch parameters — adds the target \c status filter if present.
    hash<auto> getExtraFetchParams() {
        hash<auto> rv = {};
        *string status = getTargetStatus();
        if (status.val()) {
            rv.status = status;
        }
        return rv;
    }

    #! Returns the target status code that defines this event (e.g. \c PACKED, \c RECEIVED).
    /** Subclasses must override. Return \c NOTHING to omit the status filter.
    */
    abstract *string getTargetStatus();
}

} # namespace KatanaDataProvider
