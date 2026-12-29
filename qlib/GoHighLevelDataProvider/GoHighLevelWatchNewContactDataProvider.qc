# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GoHighLevelWatchNewContactDataProvider.qc GoHighLevel watch new contact trigger provider

/*  GoHighLevelWatchNewContactDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GoHighLevelDataProvider module
public namespace GoHighLevelDataProvider {

#! Watch for new contacts created in GoHighLevel
public class GoHighLevelWatchNewContactDataProvider inherits GoHighLevelWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_CONTACT,
            "desc": "Watch for new contacts created in GoHighLevel",
            "type": "GoHighLevelWatchNewContactDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(GoHighLevelRestClient::GoHighLevelRestClientIo rest, *hash<auto> options)
            : GoHighLevelWatchDataProviderBase(rest, options) {
    }

    #! Returns the provider name
    string getName() {
        return EVENT_NEW_CONTACT;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Watch for new contacts created in GoHighLevel";
    }

    #! Fetches the contacts that were added at or after the given date
    /** The service filters and sorts the contacts by the time when they were added, and is asked for all pages
    */
    private list<hash<auto>> fetchRecords(date since) {
        hash<auto!> body = {
            "pageLimit": DefaultPageSize,
            "filters": ({
                "field": "dateAdded",
                "operator": "range",
                "value": {"gte": formatDateTimeGHL(since)},
            },),
            "sort": ({"field": "dateAdded", "direction": "asc"},),
        };
        list<hash<auto>> rv = ();
        hash<string, bool> seen = {};
        int page = 0;
        while (True) {
            hash<auto> response = doPost("contacts/search", body);
            *list<auto> contacts = response.contacts;
            # the position in the list for the service is no part of the contact
            map rv += $1 - "searchAfter", contacts;
            if (contacts.size() < DefaultPageSize) {
                break;
            }
            *list<auto> last = contacts.last().searchAfter;
            if (!last) {
                throw "GOHIGHLEVEL-API-ERROR", "the last contact of a full page has no \"searchAfter\" value, so that "
                    "the next page cannot be requested";
            }
            AbstractDataProvider::checkPaginationProgress(\seen, make_json(last), ++page);
            body.searchAfter = last;
        }
        return rv;
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_NEW_CONTACT;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the data type for contact event records
    private AbstractDataProviderType getRecordDataType() {
        return new GoHighLevelContactDataType();
    }

    #! Returns fake example data for contacts
    private hash<auto> getFakeExampleData() {
        return {
            "id": "EXAMPLE_CONTACT_12345",
            "firstName": "John",
            "lastName": "Smith",
            "name": "John Smith",
            "email": "john.smith@example.com",
            "phone": "+1-555-123-4567",
            "companyName": "Acme Corporation",
            "address1": "123 Main St",
            "city": "Austin",
            "state": "TX",
            "country": "US",
            "postalCode": "73301",
            "tags": ("customer", "vip"),
            "source": "website",
            "dateAdded": "2026-01-30T10:30:00.000Z",
            "dateUpdated": "2026-01-30T10:30:00.000Z",
            "locationId": "EXAMPLE_LOCATION_12345",
        };
    }
}

} # namespace GoHighLevelDataProvider
