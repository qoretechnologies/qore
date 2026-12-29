# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationItemOrderNotifyEventDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShipStationDataProvider module
public namespace ShipStationDataProvider {

#! ShipStation item order notify event data provider - watches for order events with item details
public class ShipStationItemOrderNotifyEventDataProvider inherits ShipStationBaseEventDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "ShipStationItemOrderNotifyEventDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_observable": True,
        };

        #! Constructor options
        const ConstructorOptions = ShipStationDataProviderBase::BaseConstructorOptions + LocalOptions;
    }

    private {
        #! Event data type
        static ShipStationItemOrderNotifyEventDataType eventDataType();
    }

    #! Creates the object with a REST client
    constructor(ShipStationRestClient::ShipStationRestClientIo rest, *hash<auto> options)
            : ShipStationBaseEventDataProvider(rest, options) {
    }

    #! Returns the data provider name
    string getName() {
        return EVENT_ITEM_ORDER_NOTIFY;
    }

    #! Returns the data provider description
    *string getDesc() {
        return "ShipStation item order notify event data provider - triggers when an order is created or updated, "
            "includes full item details";
    }

    #! Returns the event type
    string getEventType() {
        return EVENT_ITEM_ORDER_NOTIFY;
    }

    #! Returns the ShipStation webhook event type
    string getWebhookEventType() {
        return WEBHOOK_ITEM_ORDER_NOTIFY;
    }

    #! Returns the event data type
    AbstractDataProviderType getEventDataType() {
        return eventDataType;
    }

    #! Returns example event data - tries real API data first, falls back to fake data
    private hash<auto> getExampleEventData() {
        # Try to fetch real order data from the API (includes items)
        if (*hash<auto> order = tryFetchRealOrder(True)) {
            hash<auto> event_data = mapOrderToEventData(order, EVENT_ITEM_ORDER_NOTIFY, WEBHOOK_ITEM_ORDER_NOTIFY);
            # Add items from the order
            event_data.items = order.items;
            return event_data;
        }
        # Fall back to fake example data with items
        hash<auto> fake = getFakeOrderExampleData();
        fake.event = EVENT_ITEM_ORDER_NOTIFY;
        fake.resource_type = WEBHOOK_ITEM_ORDER_NOTIFY;
        fake.items = (
            {
                "lineItemKey": "item-001",
                "sku": "WIDGET-001",
                "name": "Widget",
                "quantity": 2,
                "unitPrice": 49.99,
            },
        );
        return fake;
    }

    #! Returns event-specific fields from the fetched order data
    private hash<auto> getEventSpecificFields(hash<auto> event_data) {
        return {
            "orderId": event_data.orderId,
            "orderNumber": event_data.orderNumber,
            "orderKey": event_data.orderKey,
            "orderDate": event_data.orderDate,
            "orderStatus": event_data.orderStatus,
            "customerEmail": event_data.customerEmail,
            "shipTo": event_data.shipTo,
            "billTo": event_data.billTo,
            "orderTotal": event_data.orderTotal,
            "storeId": event_data.advancedOptions.storeId ?? event_data.storeId,
            "items": event_data.items,
        };
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ShipStationDataProvider
