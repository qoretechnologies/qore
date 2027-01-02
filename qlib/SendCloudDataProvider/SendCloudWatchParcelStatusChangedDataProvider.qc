# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SendCloudWatchParcelStatusChangedDataProvider.qc SendCloud parcel-status-changed event provider

/*  SendCloudWatchParcelStatusChangedDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Watch provider: emits an event when a parcel's status changes
public class SendCloudWatchParcelStatusChangedDataProvider inherits SendCloudWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_PARCEL_STATUS_CHANGED,
            "type": "SendCloudWatchParcelStatusChangedDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! Last known status per parcel ID for change detection; the parcel that was noted last is at the end
        hash<string, string> known_statuses = {};

        #! The states that the next checkpoint has
        *hash<string, string> next_statuses;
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

    #! Returns the configuration that defines the feed
    /** Version 2 reads the times with the day first and has the states of the parcels in the checkpoint; the time of an
        older position can be wrong
    */
    private *hash<auto> getWatchStreamIdentityImpl() {
        return SendCloudWatchDataProviderBase::getWatchStreamIdentityImpl() + {"version": 2};
    }

    #! Restores the position and the states of the parcels
    /** A position of an earlier version has no states: the next look only notes them

        @throw WATCH-CHECKPOINT-ERROR if \c checkpoint.statuses is present and not a hash of strings
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        if (exists checkpoint.statuses && checkpoint.statuses.typeCode() != NT_HASH) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid checkpoint of parcels; expecting a hash \"statuses\"";
        }
        hash<string, string> restored = {};
        foreach hash<auto> i in (checkpoint.statuses.pairIterator()) {
            if (i.value.typeCode() != NT_STRING) {
                throw "WATCH-CHECKPOINT-ERROR", "invalid checkpoint of parcels; the statuses must be strings";
            }
            restored{i.key} = i.value;
        }
        SendCloudWatchDataProviderBase::restoreCheckpoint(checkpoint);
        known_statuses = restored;
    }

    #! Stores the position together with the states of the parcels
    private persistCheckpoint(hash<auto> checkpoint) {
        SendCloudWatchDataProviderBase::persistCheckpoint(checkpoint + {
            "statuses": next_statuses ?? known_statuses,
        });
    }

    #! Returns the parcels with a new state
    /** Parcels that are seen for the first time are noted and not reported, as it is not known if their state changed.
        A changed state is noted only after its event was delivered.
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
        # with nothing to report, the position moves on, so that the next request does not return the same parcels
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

    #! All parcels that fetchWatchItems() returns have a new state, whatever their time is
    private bool isNewWatchItem(hash<WatchItemInfo> item) {
        return True;
    }

    #! Durably notes the state of the parcel and the position
    private advanceWatchCursor(hash<WatchItemInfo> item) {
        hash<string, string> noted = known_statuses;
        noteStatus(\noted, item);
        next_statuses = noted;
        on_exit next_statuses = NOTHING;
        # the state decides if a parcel is reported; one from the second before the position does not move it back
        commitCheckpoint(max(last_check, cast<date>(item.order_key)), item.id);
        known_statuses = noted;
    }

    #! Puts the state of the given parcel at the end of the states
    /** Above @ref SendCloudDataProvider::MaxSeenIds "MaxSeenIds" parcels, the one that was noted first is left out
    */
    private static noteStatus(reference<hash<string, string>> statuses, hash<WatchItemInfo> item) {
        remove statuses{item.id};
        statuses{item.id} = getStatus(item.data);
        if (statuses.size() > MaxSeenIds) {
            remove statuses{statuses.firstKey()};
        }
    }

    #! Returns the state of the parcel
    private static string getStatus(hash<auto> parcel) {
        return string(parcel.status.id ?? parcel.status.message ?? "");
    }

    #! Returns all parcels updated at or after the given time
    /** The \c /parcels endpoint (v2) has the parameter \c updated_after.  It is not stated if a parcel of exactly this
        time is included, so parcels are requested from a second earlier.
    */
    private list<hash<auto>> fetchRecords(date since) {
        date look = now_us();
        int pages;
        list<hash<auto>> rv = fetchCursorPages("parcels", "parcels", \pages, {
            "updated_after": SendCloudDataProviderBase::formatDateTime(gmtime(since - 1s)),
            "page_size": MaxPageSize,
        }, isExampleRequest() ? 1 : NOTHING);
        # a parcel that changed while the pages were read can be missing, and must not be behind the position then
        return pages == 1 ? rv : (select rv, isOlderThanLook($1, look));
    }

    #! Returns the time of the last update of the parcel
    /** The service documents the times of a parcel as <tt>DD-MM-YYYY HH:MM:SS</tt> in UTC
        (https://sendcloud.dev/api/v3/webhooks/parcel-status-changed); ISO 8601 is accepted as well.

        @return the time, or @ref nothing if the parcel has none or it cannot be read; the parcel is logged and left
        out then
    */
    *date getWatchRecordTimestamp(hash<auto> record) {
        auto val = record{getTimestampField()};
        if (val.typeCode() != NT_STRING || val !~ /^[0-9]{2}-[0-9]{2}-[0-9]{4} /) {
            return AbstractTimestampWatchDataProvider::getWatchRecordTimestamp(record);
        }
        try {
            return (new TimeZone("UTC")).date(val, "DD-MM-YYYY HH:mm:SS");
        } catch (hash<ExceptionInfo> ex) {
            # ex: INVALID-DATE; one parcel must not stop the event for all others
            return;
        }
    }

    private string getEventName() {
        return EVENT_PARCEL_STATUS_CHANGED;
    }

    private AbstractDataProviderType getRecordDataType() {
        return new SendCloudParcelDataType();
    }

    #! Use date_updated as the timestamp field for SendCloud parcels
    private string getTimestampField() {
        return "date_updated";
    }

    #! Returns fake example data for a parcel status change
    private hash<auto> getFakeExampleData() {
        return {
            "id": 12345678,
            "name": "John Doe",
            "company_name": "",
            "address": "Stadhuisplein 10",
            "city": "Eindhoven",
            "postal_code": "5611EM",
            "country": {
                "iso_2": "NL",
                "iso_3": "NLD",
                "name": "Netherlands",
            },
            "telephone": "+31201234567",
            "email": "john@example.com",
            "tracking_number": "3SABCD1234567",
            "tracking_url": "https://tracking.sendcloud.sc/forward?carrier=postnl&code=3SABCD1234567",
            "status": {
                "id": 11,
                "message": "Delivered",
            },
            "date_created": "2026-04-22T10:00:00+00:00",
            "date_updated": "2026-04-22T15:30:00+00:00",
            "date_announced": "2026-04-22T10:05:00+00:00",
        };
    }
}

} # namespace SendCloudDataProvider
