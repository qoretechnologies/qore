# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ClickFunnelsWatchDataProviders.qc ClickFunnels polling watch data providers

/*  ClickFunnelsWatchDataProviders.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

public namespace ClickFunnelsDataProvider {

#! Watch for new contacts in ClickFunnels
public class ClickFunnelsWatchNewContactDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_CONTACT_CREATED,
            "desc": "Watch for new contacts created in ClickFunnels",
            "type": "ClickFunnelsWatchNewContactDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {}
    string getName() { return EVENT_CONTACT_CREATED; }
    *string getDesc() { return "Watch for new contacts created in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("contacts"));
    }
    private string getEventName() { return EVENT_CONTACT_CREATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsContactDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "John", "last_name": "Smith",
            "email_address": "john.smith@example.com",
        };
    }
}

#! Watch for updated contacts in ClickFunnels
public class ClickFunnelsWatchUpdatedContactDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_CONTACT_UPDATED,
            "desc": "Watch for updated contacts in ClickFunnels",
            "type": "ClickFunnelsWatchUpdatedContactDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {}
    string getName() { return EVENT_CONTACT_UPDATED; }
    *string getDesc() { return "Watch for updated contacts in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("contacts"), True);
    }
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.updated_at ?? record.created_at;
        if (ts) { return date(ts); }
    }
    private string getEventName() { return EVENT_CONTACT_UPDATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsContactDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "first_name": "John", "last_name": "Smith",
            "email_address": "john.smith@example.com",
        };
    }
}

#! Watch for new orders in ClickFunnels
public class ClickFunnelsWatchNewOrderDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_ORDER_CREATED,
            "desc": "Watch for new orders created in ClickFunnels",
            "type": "ClickFunnelsWatchNewOrderDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {}
    string getName() { return EVENT_ORDER_CREATED; }
    *string getDesc() { return "Watch for new orders created in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("orders"));
    }
    private string getEventName() { return EVENT_ORDER_CREATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsOrderDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "order_number": "1001", "status": "paid", "total_amount": "49.99",
        };
    }
}

#! Watch for updated orders in ClickFunnels
public class ClickFunnelsWatchUpdatedOrderDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_ORDER_UPDATED,
            "desc": "Watch for updated orders in ClickFunnels",
            "type": "ClickFunnelsWatchUpdatedOrderDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {}
    string getName() { return EVENT_ORDER_UPDATED; }
    *string getDesc() { return "Watch for updated orders in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("orders"), True);
    }
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.updated_at ?? record.created_at;
        if (ts) { return date(ts); }
    }
    private string getEventName() { return EVENT_ORDER_UPDATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsOrderDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "contact_id": 67890, "order_number": 1001, "currency": "USD",
            "total_amount": "99.99", "status": "paid",
        };
    }
}

#! Watch for completed orders in ClickFunnels
/** An order is completed if its service status is \c completed: a one-time order that was paid, or a subscription
    order whose service period has run out.  The watch reads the orders that were changed last, and reports each order
    once.

    It does not report an order that was completed before its start or its start date.  ClickFunnels does not say when
    an order was completed, so this is decided as follows:
    - an order that was created after the start was also completed after it
    - a one-time order counts as completed when its first invoice was paid, also if a user set the order to completed
      later
    - a subscription order was completed at the end of the time that was paid for.  If this end is still to come, or
      if it is not known, the order was completed after its last payment, which is enough if this payment was made after
      the start

    If none of these shows that a completed order was completed after the start, it is not reported, and the log has a
    message.  This is the case for an order that existed before the start, and that is completed without an invoice, or
    that was paid before the start and is set to completed after it.

    The watch remembers the orders that it reported last, see @ref MinReportedOrders.  When it forgets older ones, the
    time until which it reported these takes the place of the start.  So an order can also be left out, with a message
    in the log, if it was paid, but not set to completed, before the last 1,000 orders were completed.  The same can
    happen to any order if errors end several polls in a row early, and more than 1,000 orders are completed in this
    time.
*/
public class ClickFunnelsWatchCompletedOrderDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_ORDER_COMPLETED,
            "desc": "Watch for completed orders in ClickFunnels",
            "type": "ClickFunnelsWatchCompletedOrderDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions + {
                "start_date": WatchConstructorOptions.start_date + {
                    "short_desc": "Only detect orders completed after this date",
                    "desc": "Only detect orders completed after this date/time",
                },
            },
        };

        #! The service status of a completed order
        /** @since ClickFunnelsDataProvider 1.6
        */
        const CompletedStatus = "completed";

        #! The type of a subscription order
        /** @since ClickFunnelsDataProvider 1.6
        */
        const SubscriptionOrderType = "subscription-order";

        #! The watch remembers at least this number of the orders that it reported last, and at most twice as many
        /** This is the number of the orders that a poll reads, so that a poll forgets only orders that earlier polls
            reported

            @since ClickFunnelsDataProvider 1.6
        */
        const MinReportedOrders = MaxRecordsPerPoll;
    }

    private {
        #! Only orders that were completed after this time are reported
        /** This is the start of the watch at first, and later the time until which it has forgotten the orders that it
            reported
        */
        date completed_after;

        #! The IDs of the orders reported last
        hash<string, bool> reported = {};

        #! The IDs of the orders reported before the ones in @ref reported
        hash<string, bool> reported_before = {};

        #! All orders in @ref reported_before were completed at this time or earlier
        *date reported_before_until;
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {
        # an order of exactly the start date is reported, as in the other watches
        *date start_date = configured_start_date ?? action_start_date;
        completed_after = exists start_date ? start_date - 1us : getLastCheck();
    }
    string getName() { return EVENT_ORDER_COMPLETED; }
    *string getDesc() { return "Watch for completed orders in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("orders"), True);
    }
    private *date getRecordTimestamp(hash<auto> record) {
        *string ts = record.updated_at ?? record.created_at;
        if (ts) { return date(ts); }
    }
    private string getEventName() { return EVENT_ORDER_COMPLETED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsOrderDataType(); }

    #! Raises the event for a changed order if it was completed and not reported yet
    /** Also the other orders are items of the watch, so that each change is looked at only once
    */
    private dispatchWatchItem(hash<WatchItemInfo> item, auto payload, list<hash<WatchItemInfo>> superseded) {
        if (payload.service_status != CompletedStatus || reported{item.id} || reported_before{item.id}
                || !isCompletedAfterStart(item.id, payload)) {
            return;
        }
        ClickFunnelsWatchDataProviderBase::dispatchWatchItem(item, payload, superseded);
        if (reported.size() >= MinReportedOrders) {
            # the orders that are forgotten now were reported until this time.  If one of them is changed, it is not
            # reported again, except if the time of its completion is a later one now: its first invoice was paid
            # after it was reported, or the end of the time that is paid for has come since
            if (reported_before_until) {
                completed_after = max(completed_after, reported_before_until);
            }
            reported_before = reported;
            reported_before_until = item.order_key;
            reported = {};
        }
        reported{item.id} = True;
    }

    #! Returns True if a completed order was completed after @ref completed_after
    private bool isCompletedAfterStart(string id, hash<auto> order) {
        *date created = getTime(order.created_at);
        if (created && created > completed_after) {
            return True;
        }
        *date completed = getCompletionTime(id, order);
        if (completed && completed > completed_after) {
            return True;
        }
        logWatchInfo("%s: the order %y is completed, but ClickFunnels does not show that this was after %s; this "
            "change raises no event", getEventName(), id, completed_after.format("YYYY-MM-DD HH:mm:SS Z"));
        return False;
    }

    #! Returns a time that is not after the completion of the order, and as close to it as ClickFunnels tells
    private *date getCompletionTime(string id, hash<auto> order) {
        bool subscription = order.order_type == SubscriptionOrderType;
        if (subscription) {
            *date paid_until = getTime(order.paid_until);
            if (paid_until && paid_until <= now_us()) {
                return paid_until;
            }
        }
        list<auto> invoices;
        try {
            invoices = fetchAllPages("orders/" + encode_url(id, True) + "/invoices", {"per_page": MaxPageSize},
                MaxRecordsPerPoll);
        } catch (hash<ExceptionInfo> ex) {
            # the order was deleted in the meantime, or its invoices cannot be read with this key; all other errors stop
            # the poll here, and the next one tries it again
            auto status = get_exception_arg_hash(ex.arg).status_code;
            if (status != 403 && status != 404) {
                rethrow;
            }
            log(LoggerLevel::WARN, "%s: cannot read the invoices of the order %y: %s", getEventName(), id,
                log_get_masked_exception_summary(ex));
            return;
        }
        list<date> paid = map getTime($1.paid_at), invoices, exists getTime($1.paid_at);
        if (paid) {
            return subscription ? max(paid) : min(paid);
        }
    }

    #! Returns a date and time of ClickFunnels, if there is one
    private static *date getTime(auto value) {
        if (!value.val()) {
            return;
        }
        try {
            return date(value);
        } catch (hash<ExceptionInfo> ex) {
            # ex: INVALID-DATE; the time is not known
            return;
        }
    }

    #! Stores the orders that were reported with the position
    private persistCheckpoint(hash<auto> checkpoint) {
        ClickFunnelsWatchDataProviderBase::persistCheckpoint(checkpoint + {
            "completed_after": completed_after,
            "reported": keys reported,
            "reported_before": keys reported_before,
            "reported_before_until": reported_before_until,
        });
    }

    #! Restores the position and the orders that were reported
    /** If the position is not used, for example because the trigger has another workspace or an earlier start date now,
        the orders that were reported are left out as well: the trigger starts anew
    */
    private restoreCheckpoint(hash<auto> checkpoint) {
        ClickFunnelsWatchDataProviderBase::restoreCheckpoint(checkpoint);
        bool with_orders = exists checkpoint.completed_after;
        if (with_orders && (!isTime(checkpoint.completed_after) || !isIdList(checkpoint.reported)
                || !isIdList(checkpoint.reported_before)
                || (exists checkpoint.reported_before_until && !isTime(checkpoint.reported_before_until)))) {
            throw "WATCH-CHECKPOINT-ERROR", "invalid checkpoint of the watch for completed orders; expecting absolute "
                "date/time values and lists of order IDs";
        }
        if (getLastCheck() != checkpoint.last_check
                || (checkpoint.hasKey("choice") && checkpoint.choice != getWatchChoiceImpl())) {
            return;
        }
        if (!with_orders) {
            # stored before version 1.6: the time when the newest order was created that was reported
            completed_after = getLastCheck();
            return;
        }
        completed_after = checkpoint.completed_after;
        reported = getIds(checkpoint.reported);
        reported_before = getIds(checkpoint.reported_before);
        reported_before_until = checkpoint.reported_before_until;
    }

    private static bool isTime(auto value) {
        return value.typeCode() == NT_DATE && value.absolute();
    }

    private static bool isIdList(auto value) {
        return value.typeCode() == NT_LIST && !(select value, $1.typeCode() != NT_STRING || !$1.val());
    }

    private static hash<string, bool> getIds(list<auto> ids) {
        hash<string, bool> rv = {};
        map rv{$1} = True, ids;
        return rv;
    }

    #! Returns example event data: a completed order if one of the orders is completed
    private auto getExampleEventDataImpl(string event_id) {
        try {
            if (*hash<auto> order = (select fetchRecords(now_us()), $1.service_status == CompletedStatus)[0]) {
                return order;
            }
        } catch () {
        }
        return getFakeExampleData();
    }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "contact_id": 67890, "order_number": 1001, "currency": "USD",
            "total_amount": "99.99", "order_type": "one-time-order", "billing_status": "paid",
            "service_status": CompletedStatus,
        };
    }
}

#! Watch for new form submissions in ClickFunnels
public class ClickFunnelsWatchNewFormSubmissionDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_FORM_SUBMISSION_CREATED,
            "desc": "Watch for new form submissions in ClickFunnels",
            "type": "ClickFunnelsWatchNewFormSubmissionDataProvider",
            "supports_observable": True,
            # the form is read by its own ID; the workspace is only needed for the list of values
            "constructor_options": WatchConstructorOptions + {
                "workspace_id": WatchConstructorOptions.workspace_id + {"required": False},
                "form_id": <DataProviderOptionInfo>{
                    "display_name": "Form ID",
                    "short_desc": "The form to watch for submissions",
                    "type": AbstractDataProviderType::get(SoftStringType),
                    "desc": "The ID of the form to watch for new submissions",
                    "required": True,
                    "ref_data": "forms",
                    "depends_on": ("workspace_id",),
                },
            },
        };
    }

    private { *string form_id; }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {
        form_id = options.form_id;
    }

    #! Returns the form; its ID is unique, and the workspace only serves to look it up
    private hash<auto> getWatchFilterIdentity() {
        return {"form_id": form_id};
    }

    string getName() { return EVENT_FORM_SUBMISSION_CREATED; }
    *string getDesc() { return "Watch for new form submissions in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        if (!form_id.val()) {
            throw "CLICKFUNNELS-ERROR", "the \"form_id\" option is required; it names the form to watch";
        }
        return fetchNewest("forms/" + form_id + "/submissions");
    }
    private string getEventName() { return EVENT_FORM_SUBMISSION_CREATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsFormSubmissionDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "form_id": 67890, "contact_id": 11111, "page_id": 22222,
        };
    }
}

#! Watch for new course enrollments in ClickFunnels
public class ClickFunnelsWatchNewEnrollmentDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EnrollmentCreatedProviderName,
            "desc": "Watch for new course enrollments in ClickFunnels",
            "type": "ClickFunnelsWatchNewEnrollmentDataProvider",
            "supports_observable": True,
            # the course is read by its own ID; the workspace is only needed for the list of values
            "constructor_options": WatchConstructorOptions + {
                "workspace_id": WatchConstructorOptions.workspace_id + {"required": False},
                "course_id": <DataProviderOptionInfo>{
                    "display_name": "Course ID",
                    "short_desc": "The course to watch for enrollments",
                    "type": AbstractDataProviderType::get(SoftStringType),
                    "desc": "The ID of the course to watch for new enrollments",
                    "required": True,
                    "ref_data": "courses",
                    "depends_on": ("workspace_id",),
                },
            },
        };
    }

    private { *string course_id; }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {
        course_id = options.course_id;
    }

    #! Returns the course; its ID is unique, and the workspace only serves to look it up
    private hash<auto> getWatchFilterIdentity() {
        return {"course_id": course_id};
    }

    string getName() { return EnrollmentCreatedProviderName; }
    *string getDesc() { return "Watch for new course enrollments in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        if (!course_id.val()) {
            throw "CLICKFUNNELS-ERROR", "the \"course_id\" option is required; it names the course to watch";
        }
        return fetchNewest("courses/" + course_id + "/enrollments");
    }
    private string getEventName() { return EVENT_ENROLLMENT_CREATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsEnrollmentDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "course_id": 67890, "contact_id": 11111,
            "suspended": False, "completed": False,
        };
    }
}

#! Watch for new fulfillments in ClickFunnels
public class ClickFunnelsWatchNewFulfillmentDataProvider inherits ClickFunnelsWatchDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_FULFILLMENT_CREATED,
            "desc": "Watch for new fulfillments in ClickFunnels",
            "type": "ClickFunnelsWatchNewFulfillmentDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    constructor(ClickFunnelsRestClient::ClickFunnelsRestClientIo rest, *hash<auto> options)
            : ClickFunnelsWatchDataProviderBase(rest, options) {}
    string getName() { return EVENT_FULFILLMENT_CREATED; }
    *string getDesc() { return "Watch for new fulfillments in ClickFunnels"; }

    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(getWorkspacePath("fulfillments"));
    }
    private string getEventName() { return EVENT_FULFILLMENT_CREATED; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
    private AbstractDataProviderType getRecordDataType() { return new ClickFunnelsFulfillmentDataType(); }
    private hash<auto> getFakeExampleData() {
        return ClickFunnelsWatchDataProviderBase::getFakeExampleData() + {
            "contact_id": 67890, "status": "fulfilled",
            "tracking_code": "1Z999AA10123456784", "shipping_provider": "UPS",
        };
    }
}

} # namespace ClickFunnelsDataProvider
