# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SendCloudWatchReturnUpdatedDataProvider.qc SendCloud return-updated event provider

/*  SendCloudWatchReturnUpdatedDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SendCloudDataProvider module
public namespace SendCloudDataProvider {

#! Watch provider: emits an event when a return is created or its state changes
/** A return has no time of its last change, and the service can neither select nor sort returns by one, so each look
    reads all returns.  The ID by which a return is known has a digest of its state: another state is another ID, and is
    reported once; see @ref DataProvider::WUR_FULL_LIST "WUR_FULL_LIST".  The returns of the first look are not
    reported.
*/
public class SendCloudWatchReturnUpdatedDataProvider inherits SendCloudWatchDataProviderBase {
    public {
        #! Constructor options for the watch provider
        const ReturnWatchConstructorOptions = WatchConstructorOptions - "start_date";

        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_RETURN_UPDATED,
            "type": "SendCloudWatchReturnUpdatedDataProvider",
            "supports_observable": True,
            "constructor_options": ReturnWatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! True if every return that was known before the current look is in its list
        bool all_known_listed = False;
    }

    #! Creates the object with a REST client and options
    constructor(*RestClientIo::RestClientIo rest, *hash<auto> options)
            : SendCloudWatchDataProviderBase(rest, options) {
    }

    string getName() {
        return ProviderInfo.name;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns all returns of the account
    private list<hash<auto>> fetchRecords(date since) {
        if (isExampleRequest()) {
            return fetchAllCursorPages("returns", "returns", {"page_size": MaxPageSize}, 1);
        }
        # one return above the limit is enough: the base class refuses the list then
        list<hash<auto>> rv = fetchAllCursorPages("returns", "returns", {"page_size": MaxPageSize}, MaxUndatedIds + 1);
        hash<string, bool> ids = map {string($1.id): True}, rv;
        all_known_listed = !(map $1, getKnownUndatedIds(), !ids{$1.split("/")[0]});
        return rv;
    }

    #! Returns no field, because a return has no time of its last change
    private string getTimestampField() {
        return "";
    }

    #! Returns have no time of their last change, so they are known by their IDs
    private string getUndatedRecords() {
        return WUR_FULL_LIST;
    }

    #! An earlier state is forgotten at once if no known return is missing: the return can have it again
    private bool isUndatedListConfirmed() {
        return all_known_listed;
    }

    #! Returns the ID of the return with a digest of its state: a change of the state is an update
    /** Each part of the state has its length, so that two states cannot give the same string
    */
    private *string getWatchRecordId(hash<auto> record) {
        if (!exists record.id) {
            return;
        }
        list<string> parts = map string($1 ?? ""), (
            record.incoming_parcel_status.id,
            record.incoming_parcel_status.global_status_slug ?? record.incoming_parcel_status.message,
            record.delivered_at,
            record.refund.refunded_at,
            record.status,
        );
        string state = foldl $1 + $2, (map sprintf("%d:%s", $1.size(), $1), parts);
        # a part of the digest is enough to see a change, and the IDs of all returns are stored
        return sprintf("%s/%s", record.id, state.toMD5().toHex()[0..15]);
    }

    private string getEventName() {
        return EVENT_RETURN_UPDATED;
    }

    private AbstractDataProviderType getRecordDataType() {
        return new SendCloudReturnDataType();
    }

    #! Returns fake example data for a return update
    private hash<auto> getFakeExampleData() {
        return {
            "id": 98765,
            "created_at": "2026-04-20T10:00:00+00:00",
            "incoming_parcel_status": {
                "id": 11,
                "message": "Delivered",
                "global_status_slug": "delivered",
            },
            "reason": "damaged",
            "tracking_number": "3SABCD7654321",
            "products": (
                {
                    "description": "Blue T-shirt",
                    "quantity": 1,
                    "value": "25.00",
                    "sku": "TSHIRT-BLUE-M",
                    "return_reason": 1,
                },
            ),
            "refund": {
                "refund_type": "money",
                "total_refund": "25.00",
            },
        };
    }
}

} # namespace SendCloudDataProvider
