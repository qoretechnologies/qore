# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KatanaWatchNewManufacturingOrdersDataProvider.qc Polling watch for newly created manufacturing orders

/*  Copyright (C) 2026 Qore Technologies, s.r.o.  MIT License - see COPYING. */

public namespace KatanaDataProvider {

#! Watch provider: fires once per newly created manufacturing order.
public class KatanaWatchNewManufacturingOrdersDataProvider inherits KatanaWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_MOS,
            "desc": "Fires when a new manufacturing order is created in Katana.",
            "type": "KatanaWatchNewManufacturingOrdersDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : KatanaWatchDataProviderBase(rest, options) {
    }

    string getName() { return ProviderInfo.name; }
    string getEndpoint() { return "manufacturing_orders"; }
    string getEventName() { return EVENT_NEW_MOS; }
    string getTimestampField() { return "created_at"; }

    AbstractDataProviderType getRecordDataType() {
        return new KatanaManufacturingOrderDataType();
    }

    list<hash<auto>> fetchRecords(date since) {
        hash<auto> params = {
            "created_at_min": KatanaDataProviderBase::formatUtcIso8601(since),
            "limit": MaxPageSize,
        };
        try {
            return doGetList(getEndpoint(), params);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::error(sprintf("Error fetching new manufacturing orders: %s: %s", ex.err,
                log_get_masked_exception_desc(ex)));
            return ();
        }
    }

    hash<auto> getFakeExampleData() {
        return {
            "id": 7001,
            "order_no": "MO-0001",
            "variant_id": 555,
            "status": "NOT_STARTED",
            "quantity": 100,
            "created_at": "2026-05-01T14:00:00Z",
            "updated_at": "2026-05-01T14:00:00Z",
        };
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

} # namespace KatanaDataProvider
