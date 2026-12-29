# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AftershipDataProvider module definition

/** AftershipWatchTrackingStatusDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the AftershipDataProvider module
public namespace AftershipDataProvider {
#! Watch provider for tracking status changes
public class AftershipWatchTrackingStatusDataProvider inherits AftershipWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_TRACKING_STATUS_CHANGED,
            "type": "AftershipWatchTrackingStatusDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! Last known status per tracking ID for change detection; the tracking that was noted last is at the end
        hash<string, string> known_statuses = {};

        #! The states that the next checkpoint has
        *hash<string, string> next_statuses;
    }

    constructor(RestClientIo::RestClientIo rest, *hash<auto> options)
            : AftershipWatchDataProviderBase(rest, options) {
    }

    constructor(*hash<auto> options) : AftershipWatchDataProviderBase(options) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Restores the position and the states of the trackings
    /** A position of an earlier version has no states: the next look only notes them
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (exists checkpoint.statuses && checkpoint.statuses.typeCode() != NT_HASH) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid checkpoint of trackings; expecting a hash \"statuses\"";
        }
        hash<string, string> restored = {};
        foreach hash<auto> i in (checkpoint.statuses.pairIterator()) {
            if (i.value.typeCode() != NT_STRING) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid checkpoint of trackings; the statuses must be strings";
            }
            restored{i.key} = i.value;
        }
        AftershipWatchDataProviderBase::restoreCheckpoint(checkpoint);
        known_statuses = restored;
    }

    #! Stores the position together with the states of the trackings
    private persistCheckpoint(hash<auto> checkpoint) {
        AftershipWatchDataProviderBase::persistCheckpoint(checkpoint + {
            "statuses": next_statuses ?? known_statuses,
        });
    }

    #! Returns the trackings with a new state
    /** Trackings that are seen for the first time are noted and not reported, as it is not known if their state
        changed.  A changed state is noted only after its event was delivered.
    */
    private list<hash<WatchItemInfo>> fetchWatchItems() {
        list<hash<WatchItemInfo>> items = ();
        hash<string, string> noted = known_statuses;
        *hash<WatchItemInfo> last;
        foreach hash<WatchItemInfo> item in (AbstractTimestampWatchDataProvider::fetchWatchItems()) {
            *string known = known_statuses{item.id};
            if (!exists known) {
                noteStatus(\noted, item);
            } else if (known != getStatus(item.data)) {
                push items, item;
                continue;
            }
            if (!exists last || item.order_key > last.order_key) {
                last = item;
            }
        }
        if (isStopping()) {
            return ();
        }
        # with nothing to report, the position moves on, so that the next request does not return the same trackings
        bool move = !items && exists last && last.order_key > last_check;
        if (move || noted != known_statuses) {
            next_statuses = noted;
            on_exit next_statuses = NOTHING;
            # the IDs of the position are not used, see isNewWatchItem()
            commitCheckpoint(move ? last.order_key : last_check, last.id);
            known_statuses = noted;
        }
        return items;
    }

    #! All trackings that fetchWatchItems() returns have a new state, whatever their time is
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        return True;
    }

    #! Durably notes the state of the tracking and the position
    private advanceWatchCursor(hash<WatchItemInfo> item) {
        hash<string, string> noted = known_statuses;
        noteStatus(\noted, item);
        next_statuses = noted;
        on_exit next_statuses = NOTHING;
        # the state decides if a tracking is reported; one from the second before the position does not move it back
        commitCheckpoint(max(last_check, cast<date>(item.order_key)), item.id);
        known_statuses = noted;
    }

    #! Puts the state of the given tracking at the end of the states
    /** Above @ref AftershipWatchDataProviderBase::MaxSeenIds "MaxSeenIds" trackings, the one that was noted first is
        left out
    */
    private static noteStatus(reference<hash<string, string>> statuses, hash<WatchItemInfo> item) {
        remove statuses{item.id};
        statuses{item.id} = getStatus(item.data);
        if (statuses.size() > MaxSeenIds) {
            remove statuses{statuses.firstKey()};
        }
    }

    #! Returns the state of the tracking
    private static string getStatus(hash<auto> tracking) {
        return string(tracking.tag ?? "");
    }

    #! Returns all trackings updated at or after the given time
    /** It is not stated if a tracking of exactly this time is included, so trackings are requested from a second
        earlier.  Their order is not stated either.
    */
    private list<hash<auto>> fetchRecords(date since) {
        string path = "trackings?updated_at_min="
            + encode_url(gmtime(since - 1s).format("YYYY-MM-DDTHH:mm:SS") + "Z", True) + "&limit=" + MaxPageSize;
        date look = now_us();
        list<hash<auto>> rv = ();
        hash<string, bool> seen_tokens = {};
        int page = 1;
        *string cursor;
        while (True) {
            *hash<auto> data = doTrackingCommand("GET", path + (cursor ? "&cursor=" + encode_url(cursor, True) : ""))
                .body.data;
            rv += data.trackings ?? ();
            cursor = data.pagination.next_cursor;
            if (isExampleRequest() || (!data.pagination.has_next_page && !cursor.val())) {
                break;
            }
            if (!cursor.val()) {
                throw "PAGINATION-ERROR", "Aftership returned no cursor for the next page of trackings";
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page);
        }
        # a tracking that changed while the pages were read can be missing, and must not be behind the position then
        return page == 1 ? rv : (select rv, isOlderThanLook($1, look));
    }

    #! Returns fake example data for tracking status changes
    private hash<auto> getFakeExampleData() {
        return {
            "id": "abcdef1234567890abcdef1234567890",
            "tracking_number": "1Z999AA10123456784",
            "slug": "ups",
            "tag": "Delivered",
            "subtag": "Delivered_001",
            "subtag_message": "Package delivered",
            "title": "Order #12345",
            "customer_name": "Jane Smith",
            "order_id": "ORD-12345",
            "order_number": "#12345",
            "origin_country_region": "USA",
            "destination_country_region": "USA",
            "destination_city": "San Francisco",
            "destination_state": "CA",
            "expected_delivery": "2026-03-30",
            "signed_by": "Jane Smith",
            "transit_time": 3,
            "shipment_package_count": 1,
            "courier_tracking_link": "https://www.ups.com/track?tracknum=1Z999AA10123456784",
            "created_at": "2026-03-27T10:00:00Z",
            "updated_at": "2026-03-30T14:30:00Z",
        };
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_TRACKING_STATUS_CHANGED;
    }

    #! Returns the record data type
    private AbstractDataProviderType getRecordDataType() {
        return AftershipTrackingDataType;
    }
}
}
