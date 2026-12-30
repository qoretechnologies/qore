# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreFindProductAvailabilityDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Cin7Core product availability collection data provider
public class Cin7CoreFindProductAvailabilityDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "find-product-availability",
            "desc": "Cin7Core product availability data provider - check stock levels across locations",
            "type": "Cin7CoreFindProductAvailabilityDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "search_options": SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "ID": <DataProviderOptionInfo>{
                "display_name": "Product ID",
                "short_desc": "Filter by product ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Return availability for a specific product by ID",
                "preselected": True,
            },
            "SKU": <DataProviderOptionInfo>{
                "display_name": "SKU",
                "short_desc": "Filter by SKU",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by product SKU",
                "preselected": True,
            },
            "Name": <DataProviderOptionInfo>{
                "display_name": "Name",
                "short_desc": "Filter by product name",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by product name (partial match)",
            },
            "Location": <DataProviderOptionInfo>{
                "display_name": "Location",
                "short_desc": "Filter by location",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by location name",
                "preselected": True,
            },
            "Category": <DataProviderOptionInfo>{
                "display_name": "Category",
                "short_desc": "Filter by category",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by product category",
            },
            "Brand": <DataProviderOptionInfo>{
                "display_name": "Brand",
                "short_desc": "Filter by brand",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by brand. Cin7 Core has no such filter here, so the step ends with an "
                    "error if it is filled in",
            },
            "Batch": <DataProviderOptionInfo>{
                "display_name": "Batch",
                "short_desc": "Filter by batch",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter availability by batch number",
            },
            "ModifiedSince": <DataProviderOptionInfo>{
                "display_name": "Modified since",
                "short_desc": "Filter by modification date",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Return records modified after this date/time. Cin7 Core has no such filter here, so the "
                    "step ends with an error if it is filled in",
            },
            "Page": <DataProviderOptionInfo>{
                "display_name": "Page",
                "short_desc": "Page number",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Page number for pagination (starting at 1)",
            },
            "Limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Results per page",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Number of results per page (default 100, max 1000)",
            },
        };
    }

    private {
        #! Record type
        static Cin7CoreProductAvailabilityDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) : Cin7CoreDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "find-product-availability";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Cin7Core product availability data provider - check stock levels across locations";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for product availability
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        @debug(log(LoggerLevel::DEBUG, "searchRecordsImpl: search_options=%y", http_mask_value(search_options)));
        checkFilters(search_options, ("Brand", "ModifiedSince"));
        list<hash<auto>> records = doGet("/ref/productavailability", getPageParams(search_options) + getWithValues({
            "ID": search_options.ID,
            "Sku": search_options.SKU,
            "Name": search_options.Name,
            "Location": search_options.Location,
            "Category": search_options.Category,
            "Batch": search_options.Batch,
        })).ProductAvailabilityList ?? ();
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace Cin7CoreDataProvider
