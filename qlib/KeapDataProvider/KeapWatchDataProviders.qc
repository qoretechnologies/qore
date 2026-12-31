# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapWatchDataProviders.qc Keap polling watch data providers

/*  KeapWatchDataProviders.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace KeapDataProvider {

#! Watch for new contacts added in Keap
public class KeapWatchContactsAddedDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_CONTACT_ADDED,
            "desc": "Watch for new contacts added in Keap",
            "type": "KeapWatchContactsAddedDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {}

    #! Returns the provider name
    string getName() { return EVENT_CONTACT_ADDED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for new contacts added in Keap"; }

    #! Fetches new contacts since the given date
    private list<hash<auto>> fetchRecords(date since) {
        # Keap has no filter for the date of the creation
        return fetchCreated(KeapContactsDataProvider::ListInfo, "contacts", "create_time", since);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_CONTACT_ADDED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for contact event records
    private AbstractDataProviderType getRecordDataType() { return new KeapContactDataType(); }

    #! Returns fake example data for contacts
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "given_name": "John",
            "family_name": "Smith",
            "email": "john.smith@example.com",
        };
    }
}

#! Watch for updated contacts in Keap
/** A changed contact is reported at the next look.  If Keap lists a change only after a later one was reported, the
    contact is not reported before it changes again.  The other triggers leave the records of the last minute to the
    next look for this reason; here, a contact that changes again within each minute would not be reported until this
    ends.
*/
public class KeapWatchContactsUpdatedDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_CONTACT_UPDATED,
            "desc": "Watch for updated contacts in Keap",
            "type": "KeapWatchContactsUpdatedDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {}

    #! Returns the provider name
    string getName() { return EVENT_CONTACT_UPDATED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for updated contacts in Keap"; }

    #! Fetches updated contacts since the given date
    private list<hash<auto>> fetchRecords(date since) {
        return fetchNewest(KeapContactsDataProvider::ListInfo, "contacts", "update_time", since, "start_update_time");
    }

    #! Returns the date of the last change, or the one of the creation if there is none
    private *date getRecordTimestamp(hash<auto> record) {
        return record.last_updated ? date(record.last_updated) : KeapWatchDataProviderBase::getRecordTimestamp(record);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_CONTACT_UPDATED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for contact event records
    private AbstractDataProviderType getRecordDataType() { return new KeapContactDataType(); }

    #! Returns fake example data for contacts
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "given_name": "John",
            "family_name": "Smith",
            "email": "john.smith@example.com",
        };
    }
}

#! Watch for tags applied to contacts in Keap
public class KeapWatchTagAppliedDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_TAG_APPLIED,
            "desc": "Watch for tags applied to contacts in Keap",
            "type": "KeapWatchTagAppliedDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions + {
                "tag_id": <DataProviderOptionInfo>{
                    "display_name": "Tag ID",
                    "short_desc": "Optional tag ID to filter contacts by",
                    "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                    "desc": "If provided, only watch for contacts with this specific tag applied",
                    "ref_data": "tags",
                },
            },
        };

        #! The largest number of IDs in a filter
        const MaxIds = 100;
    }

    private {
        #! Optional tag ID to filter by
        *string tag_id;
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {
        tag_id = options.tag_id;
    }

    #! Returns the provider name
    string getName() { return EVENT_TAG_APPLIED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for tags applied to contacts in Keap"; }

    #! Returns the values of the action that select the records of the feed
    /** A position in the contacts of one tag says nothing about those of another one.

        @since %KeapDataProvider 1.6
    */
    private hash<auto> getWatchChoiceImpl() {
        return tag_id.val() ? {"tag_id": tag_id} : {};
    }

    #! Fetches the tags that were applied to contacts since the given date, with the contacts
    private list<hash<auto>> fetchRecords(date since) {
        date look = now_us();
        # Keap's documentation says both that the tags have to be given and that one filter is enough
        list<string> tag_ids = tag_id
            ? (tag_id,)
            : (map string($1.id), fetchAllPages("tags", "tags", NOTHING, isExampleRequest() ? MaxIds : NOTHING));
        list<hash<auto>> applied = ();
        while (tag_ids) {
            applied += map ("id": $1.contact_id, "tag_id": $1.tag_id, "applied_time": $1.applied_at),
                fetchAllPages("tags/-/contacts", "contacts", {
                    "filter": sprintf("tag_ids==%s;since_applied_time==%s", (extract tag_ids, 0, MaxIds).join(","),
                        formatDateTime(since)),
                    "order_by": "applied_time desc",
                }, isExampleRequest() ? 1 : NOTHING);
        }
        # a tag that was applied while the other tags were read can be missing; the contacts of the ones that were
        # reported last are not needed
        list<string> reported = getLastIds();
        applied = select applied, isOlderThanLook($1, look) && !inlist(getRecordId($1), reported);
        hash<auto> contacts = getContacts(keys (map {$1.id: True}, applied) ?? ());
        # a contact can be missing, for example because it was deleted
        return map (contacts{$1.id} ?? {}) + $1, applied;
    }

    #! Returns the contacts with the given IDs, by their ID
    private hash<auto> getContacts(list<string> ids) {
        hash<auto> rv = {};
        while (ids) {
            map rv{$1.id} = KeapRecords::read("contacts", $1), fetchAllPages("contacts", "contacts", {
                "filter": "ids==" + (extract ids, 0, MaxIds).join(","),
                "fields": KeapContactsDataProvider::ContactFields.join(","),
            });
        }
        return rv;
    }

    #! Returns the time when the tag was applied
    private *date getRecordTimestamp(hash<auto> record) {
        return record.applied_time ? date(record.applied_time) : NOTHING;
    }

    #! A contact can get more than one tag, and the same one again
    private string getRecordId(hash<auto> record) {
        return sprintf("%s-%s-%s", record.id, record.tag_id, record.applied_time);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_TAG_APPLIED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for the applied tags
    private AbstractDataProviderType getRecordDataType() { return new KeapTagAppliedDataType(); }

    #! Returns fake example data for tag-applied contacts
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "given_name": "John",
            "family_name": "Smith",
            "email": "john.smith@example.com",
            "tag_ids": ("1", "2", "3"),
            "tag_id": "3",
            "applied_time": "2026-01-30T10:30:00Z",
        };
    }
}

#! Watch for new opportunities in Keap
public class KeapWatchOpportunitiesDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_OPPORTUNITY_ADDED,
            "desc": "Watch for new opportunities in Keap",
            "type": "KeapWatchOpportunitiesDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {}

    #! Returns the provider name
    string getName() { return EVENT_OPPORTUNITY_ADDED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for new opportunities in Keap"; }

    #! Fetches new opportunities since the given date
    private list<hash<auto>> fetchRecords(date since) {
        # Keap has no filter for the date of the creation
        return fetchCreated(KeapOpportunitiesDataProvider::ListInfo, "opportunities", "created_time", since);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_OPPORTUNITY_ADDED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for opportunity event records
    private AbstractDataProviderType getRecordDataType() { return new KeapOpportunityDataType(); }

    #! Returns fake example data for opportunities
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "opportunity_title": "New Deal",
            "stage": {"name": "Prospecting", "id": 1},
        };
    }
}

#! Watch for new orders in Keap
public class KeapWatchOrdersDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_ORDER_ADDED,
            "desc": "Watch for new orders in Keap",
            "type": "KeapWatchOrdersDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {}

    #! Returns the provider name
    string getName() { return EVENT_ORDER_ADDED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for new orders in Keap"; }

    #! Fetches new orders since the given date
    private list<hash<auto>> fetchRecords(date since) {
        date look = now_us();
        # version 1.5 stored the start of its last look and left the orders of the minute before to the next one
        list<hash<auto>> orders = fetchAllPages("orders", "orders", {
            "filter": "created_since_time==" + formatDateTime(since - ScanOverlap),
            "order_by": "id asc",
        }, isExampleRequest() ? DefaultPageSize : NOTHING, hash<auto> sub (hash<auto> record) {
            return KeapRecords::read("orders", record);
        });
        # an order that Keap lists later than a newer one must not be behind the position
        return select orders, isOlderThanLook($1, look);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_ORDER_ADDED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for order event records
    private AbstractDataProviderType getRecordDataType() { return new KeapOrderDataType(); }

    #! Returns fake example data for orders
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "title": "Example Order",
            "status": "PAID",
            "total": 49.99,
        };
    }
}

#! Watch for new tasks in Keap
public class KeapWatchTasksDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_TASK_CREATED,
            "desc": "Watch for new tasks in Keap",
            "type": "KeapWatchTasksDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {}

    #! Returns the provider name
    string getName() { return EVENT_TASK_CREATED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for new tasks in Keap"; }

    #! Fetches new tasks since the given date
    private list<hash<auto>> fetchRecords(date since) {
        # Keap does not say if its filter for the date means the creation or the last change; version 1.5 stored the
        # start of its last look and left the tasks of the minute before to the next one
        return fetchCreated(KeapTasksDataProvider::ListInfo, "tasks", "create_time", since - ScanOverlap);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_TASK_CREATED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for task event records
    private AbstractDataProviderType getRecordDataType() { return new KeapTaskDataType(); }

    #! Returns fake example data for tasks
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "title": "Follow up with client",
            "completed": False,
        };
    }
}

#! Watch for new notes in Keap
public class KeapWatchNotesDataProvider inherits KeapWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NOTE_ADDED,
            "desc": "Watch for new notes added to contacts in Keap",
            "type": "KeapWatchNotesDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions + {
                "contact_id": <DataProviderOptionInfo>{
                    "display_name": "Contact ID",
                    "short_desc": "Contact to watch for new notes; if empty, all contacts",
                    "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                    "desc": "Only the new notes of this contact are reported. If this field is empty, the new notes "
                        "of all contacts are reported",
                    "ref_data": "contacts",
                },
            },
        };
    }

    private {
        #! Contact ID to watch notes for
        *string contact_id;
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest, *hash<auto> options)
            : KeapWatchDataProviderBase(rest, options) {
        contact_id = options.contact_id;
    }

    #! Returns the provider name
    string getName() { return EVENT_NOTE_ADDED; }

    #! Returns the provider description
    *string getDesc() { return "Watch for new notes added to contacts in Keap"; }

    #! Returns the values of the action that select the records of the feed
    /** A position in the notes of one contact says nothing about those of another one.

        @since %KeapDataProvider 1.6
    */
    private hash<auto> getWatchChoiceImpl() {
        return contact_id.val() ? {"contact_id": contact_id} : {};
    }

    #! Fetches new notes since the given date
    private list<hash<auto>> fetchRecords(date since) {
        # Keap does not say if its filter for the date means the creation or the last change
        return fetchCreated(KeapNotesDataProvider::ListInfo, contact_id ? "contacts/" + contact_id + "/notes" : "notes",
            "create_time", since);
    }

    #! Returns the event name
    private string getEventName() { return EVENT_NOTE_ADDED; }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Returns the data type for note event records
    private AbstractDataProviderType getRecordDataType() { return new KeapNoteDataType(); }

    #! Returns fake example data for notes
    private hash<auto> getFakeExampleData() {
        return KeapWatchDataProviderBase::getFakeExampleData() + {
            "title": "Meeting Notes",
            "body": "Discussed project timeline and next steps.",
        };
    }
}

} # namespace KeapDataProvider
