# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KitWatchDataProviders.qc Kit polling watch data providers

/*  KitWatchDataProviders.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

public namespace KitDataProvider {

#! Watch for subscriber activation events
public class KitWatchSubscriberActivateDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_SUBSCRIBER_ACTIVATE,
            "desc": "Watch for new subscriber activations in Kit",
            "type": "KitWatchSubscriberActivateDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_SUBSCRIBER_ACTIVATE; }

    *string getDesc() { return "Watch for new subscriber activations in Kit"; }

    private list<hash<auto>> fetchRecords(date since) {
        string since_str = since.format("YYYY-MM-DDTHH:mm:SSZ");
        return fetchSubscribersByDate("created_at", {"created_after": since_str}, 1000);
    }

    private string getEventName() { return EVENT_SUBSCRIBER_ACTIVATE; }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "Jane",
            "email_address": "jane@example.com",
            "state": "active",
        };
    }
}

#! Watch for subscriber unsubscribe events
public class KitWatchSubscriberUnsubscribeDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_SUBSCRIBER_UNSUBSCRIBE,
            "desc": "Watch for subscriber unsubscribes in Kit",
            "type": "KitWatchSubscriberUnsubscribeDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_SUBSCRIBER_UNSUBSCRIBE; }

    *string getDesc() { return "Watch for subscriber unsubscribes in Kit"; }

    #! Returns the subscribers that were cancelled at or after the given time
    /** They are read from the last one back, as the service has no filter for the time of the cancellation
    */
    private list<hash<auto>> fetchRecords(date since) {
        hash<auto!> params = {
            "status": "cancelled",
            "include": "canceled_at",
            "sort_field": "canceled_at",
            "sort_order": "desc",
            "per_page": DefaultPageSize,
        };
        list<hash<auto>> rv = ();
        # the service can list a subscriber some minutes late; the next look reads the latest ones again
        date look = now_us() - MaxListDelay;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (!isStopping()) {
            hash<auto> response = doGet("subscribers", params);
            foreach hash<auto> record in (response.subscribers ?? ()) {
                *date canceled = getWatchRecordTimestamp(record);
                if (exists canceled && canceled < since) {
                    return rv;
                }
                if (isOlderThanLook(record, look)) {
                    push rv, record;
                }
            }
            if (!response.pagination.has_next_page || isExampleRequest()) {
                break;
            }
            *string after = response.pagination.end_cursor;
            if (!after.val()) {
                throw "PAGINATION-ERROR", "Kit API returned has_next_page=True for subscribers without a usable "
                    "end_cursor";
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, after, ++page_num);
            params.after = after;
        }
        return rv;
    }

    private string getEventName() { return EVENT_SUBSCRIBER_UNSUBSCRIBE; }

    private string getTimestampField() { return "canceled_at"; }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "John",
            "email_address": "john@example.com",
            "state": "cancelled",
            "canceled_at": "2026-01-31T08:15:00Z",
        };
    }
}

#! Watch for subscriber bounce events
public class KitWatchSubscriberBounceDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_SUBSCRIBER_BOUNCE,
            "desc": "Watch for subscriber bounces in Kit",
            "type": "KitWatchSubscriberBounceDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions - "start_date",
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_SUBSCRIBER_BOUNCE; }

    *string getDesc() { return "Watch for subscriber bounces in Kit"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchSubscribersByStatus("bounced");
    }

    private string getEventName() { return EVENT_SUBSCRIBER_BOUNCE; }

    #! Kit does not return the date on which a subscriber bounced
    private *date getWatchRecordTimestamp(hash<auto> record) { return NOTHING; }

    #! The subscribers are known by their IDs
    private string getUndatedRecords() {
        return last_undated_list == WUR_CHANGED_LIST ? WUR_CHANGED_LIST : WUR_FULL_LIST;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "Bob",
            "email_address": "bob@invalid.example.com",
            "state": "bounced",
        };
    }
}

#! Watch for subscriber complain events
public class KitWatchSubscriberComplainDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_SUBSCRIBER_COMPLAIN,
            "desc": "Watch for subscriber complaints in Kit",
            "type": "KitWatchSubscriberComplainDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions - "start_date",
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_SUBSCRIBER_COMPLAIN; }

    *string getDesc() { return "Watch for subscriber complaints in Kit"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchSubscribersByStatus("complained");
    }

    private string getEventName() { return EVENT_SUBSCRIBER_COMPLAIN; }

    #! Kit does not return the date on which a subscriber complained
    private *date getWatchRecordTimestamp(hash<auto> record) { return NOTHING; }

    #! The subscribers are known by their IDs
    private string getUndatedRecords() {
        return last_undated_list == WUR_CHANGED_LIST ? WUR_CHANGED_LIST : WUR_FULL_LIST;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "Alice",
            "email_address": "alice@example.com",
            "state": "complained",
        };
    }
}

#! Watch for form subscribe events
public class KitWatchFormSubscribeDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_FORM_SUBSCRIBE,
            "desc": "Watch for new form subscriptions in Kit",
            "type": "KitWatchFormSubscribeDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_FORM_SUBSCRIBE; }

    *string getDesc() { return "Watch for new form subscriptions in Kit"; }

    private list<hash<auto>> fetchRecords(date since) {
        string since_str = since.format("YYYY-MM-DDTHH:mm:SSZ");
        return fetchSubscribersByDate("created_at", {"created_after": since_str}, 1000);
    }

    private string getEventName() { return EVENT_FORM_SUBSCRIBE; }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "Charlie",
            "email_address": "charlie@example.com",
            "state": "active",
        };
    }
}

#! Watch for course subscribe events
public class KitWatchCourseSubscribeDataProvider inherits KitWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_COURSE_SUBSCRIBE,
            "desc": "Watch for new course subscriptions in Kit",
            "type": "KitWatchCourseSubscribeDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(KitRestClient::KitRestClientIo rest, *hash<auto> options)
            : KitWatchDataProviderBase(rest, options) {}

    string getName() { return EVENT_COURSE_SUBSCRIBE; }

    *string getDesc() { return "Watch for new course subscriptions in Kit"; }

    private list<hash<auto>> fetchRecords(date since) {
        string since_str = since.format("YYYY-MM-DDTHH:mm:SSZ");
        return fetchSubscribersByDate("created_at", {"created_after": since_str}, 1000);
    }

    private string getEventName() { return EVENT_COURSE_SUBSCRIBE; }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private AbstractDataProviderType getRecordDataType() { return new KitSubscriberDataType(); }

    private hash<auto> getFakeExampleData() {
        return KitWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "Diana",
            "email_address": "diana@example.com",
            "state": "active",
        };
    }
}

} # namespace KitDataProvider
