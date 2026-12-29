# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BigCommerceWatchUpdatedCustomerAddressDataProvider.qc watch provider for updated BigCommerce customer addresses

/*  BigCommerceWatchUpdatedCustomerAddressDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BigCommerceDataProvider module
public namespace BigCommerceDataProvider {

#! Watch provider that triggers when a customer address is updated in BigCommerce
/** The BigCommerce customer addresses API returns no dates, so every look reads all addresses. The ID by which an
    address is known includes a hash of its content: it changes with the content, and the address is reported. A new
    address is reported too; the ones that are there at the first look are not.
*/
public class BigCommerceWatchUpdatedCustomerAddressDataProvider inherits BigCommerceWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_CUSTOMER_ADDRESS_UPDATED,
            "desc": "Triggers when a customer address is updated in BigCommerce",
            "type": "BigCommerceWatchUpdatedCustomerAddressDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions - "start_date",
        };
    }

    private {
        #! The IDs of the addresses that were known before the current look
        hash<string, bool> known_addresses = {};
    }

    #! Creates the object with a REST client
    constructor(BigCommerceRestClient::BigCommerceRestClientIo rest, *hash<auto> options)
            : BigCommerceWatchDataProviderBase(rest, options) {
    }

    #! Returns the provider name
    string getName() {
        return EVENT_CUSTOMER_ADDRESS_UPDATED;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Triggers when a customer address is updated in BigCommerce";
    }

    #! Fetches all customer addresses
    private list<hash<auto>> fetchRecords(date since) {
        known_addresses = getKnownAddresses();
        return fetchCustomerAddresses();
    }

    #! Returns @ref True if the address was there before; there is an event of its own for new addresses
    private bool isNewUndatedRecord(hash<auto> record) {
        return known_addresses{record.id} ?? False;
    }

    #! Returns a composite record ID that includes a hash of modifiable fields
    /** This ensures that when address content changes, the ID changes, causing the
        base class to treat the updated address as a new event
    */
    private string getRecordId(hash<auto> record) {
        # Build a string from mutable address fields to detect changes
        string content = string(record.first_name ?? "") + "|"
            + string(record.last_name ?? "") + "|"
            + string(record.company ?? "") + "|"
            + string(record.address1 ?? "") + "|"
            + string(record.address2 ?? "") + "|"
            + string(record.city ?? "") + "|"
            + string(record.state_or_province ?? "") + "|"
            + string(record.postal_code ?? "") + "|"
            + string(record.country_code ?? "") + "|"
            + string(record.phone ?? "");
        # a part of the hash is enough to see a change, and the IDs of all addresses are stored
        string content_hash = content.toMD5().toHex()[0..15];
        return sprintf("%s-%s", string(record.id), content_hash);
    }

    #! Customer addresses have no date, so they are known by their IDs
    private string getUndatedRecords() {
        return WUR_FULL_LIST;
    }

    #! Customer addresses have no date
    private *date getRecordTimestamp(hash<auto> record) {
        return NOTHING;
    }

    #! Returns the event name
    private string getEventName() {
        return EVENT_CUSTOMER_ADDRESS_UPDATED;
    }

    #! Returns the record data type
    private AbstractDataProviderType getRecordDataType() {
        return new BigCommerceCustomerAddressDataType();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns fake example data for documentation/testing
    private hash<auto> getFakeExampleData() {
        return {
            "id": 1001,
            "customer_id": 1,
            "first_name": "John",
            "last_name": "Doe",
            "address1": "456 Oak Ave",
            "city": "Austin",
            "state_or_province": "TX",
            "postal_code": "78702",
            "country_code": "US",
        };
    }
}

} # namespace BigCommerceDataProvider
