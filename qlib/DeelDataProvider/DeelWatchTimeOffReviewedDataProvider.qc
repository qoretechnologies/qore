# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DeelWatchTimeOffReviewedDataProvider.qc Deel watch for reviewed time-off requests data provider

/*  DeelWatchTimeOffReviewedDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DeelDataProvider module
public namespace DeelDataProvider {

#! Watch for reviewed (approved/rejected) time-off requests in Deel
/** The watch uses \c updated_at and does not check whether a review caused the update.
*/
public class DeelWatchTimeOffReviewedDataProvider inherits DeelWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_TIME_OFF_REVIEWED,
            "desc": "Watch for reviewed (approved/rejected) time-off requests in Deel",
            "type": "DeelWatchTimeOffReviewedDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(DeelRestClient::DeelRestClientIo rest, *hash<auto> options)
            : DeelWatchDataProviderBase(rest, options) {
    }

    #! Returns the provider name
    string getName() {
        return EVENT_TIME_OFF_REVIEWED;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Watch for reviewed (approved/rejected) time-off requests in Deel";
    }

    #! Reads all pages of time-off requests before the watch applies its timestamp check
    private list<hash<auto>> fetchRecords(date since) {
        # NOTE: the Deel time_offs API does not support date filtering (no dateFrom param);
        # deduplication and time-based filtering is handled by the base class pollOnce()
        list<hash<auto>> all_records = ();
        hash<auto!> params = {"pageSize": DefaultPageSize};
        while (True) {
            hash<auto> response = doGet("time_offs", params);
            list<auto> page_data = response{"data"} ?? ();
            if (!page_data) {
                break;
            }
            all_records += page_data;
            if (!response{"has_next_page"}) {
                break;
            }
            *string next_cursor = response{"next"};
            if (!next_cursor) {
                break;
            }
            params{"next"} = next_cursor;
        }
        return all_records;
    }

    #! Returns the timestamp from a record (use updated_at for reviews)
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.updated_at;
        if (ts) {
            return date(ts);
        }
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_TIME_OFF_REVIEWED;
    }

    #! Returns the data type for time-off request event records
    private AbstractDataProviderType getRecordDataType() {
        return new DeelTimeOffRequestDataType();
    }

    #! Returns fake example data for reviewed time-off requests
    private hash<auto> getFakeExampleData() {
        return DeelWatchDataProviderBase::getFakeExampleData() + {
            "start_date": "2026-04-01",
            "end_date": "2026-04-05",
            "status": "approved",
            "notes": "Annual leave",
        };
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace DeelDataProvider
