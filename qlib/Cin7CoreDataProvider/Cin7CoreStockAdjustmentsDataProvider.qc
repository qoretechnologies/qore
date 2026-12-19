# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreStockAdjustmentsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Cin7Core stock adjustments collection data provider
public class Cin7CoreStockAdjustmentsDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "stock-adjustments",
            "desc": "Cin7Core stock adjustments data provider - list and search stock adjustments",
            "type": "Cin7CoreStockAdjustmentsDataProvider",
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
                "display_name": "Stock adjustment ID",
                "short_desc": "Filter by adjustment ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Return a specific stock adjustment by ID",
                "preselected": True,
            },
            "TaskID": <DataProviderOptionInfo>{
                "display_name": "Task ID",
                "short_desc": "Filter by task ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Return stock adjustment by task ID",
            },
            "Status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter by stock adjustment status",
                "preselected": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "Draft", "desc": "Draft adjustment"},
                    <AllowedValueInfo>{"value": "Authorized", "desc": "Authorized adjustment"},
                    <AllowedValueInfo>{"value": "Void", "desc": "Voided adjustment"},
                ),
            },
            "Location": <DataProviderOptionInfo>{
                "display_name": "Location",
                "short_desc": "Filter by location",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter by warehouse location",
            },
            "ModifiedSince": <DataProviderOptionInfo>{
                "display_name": "Modified since",
                "short_desc": "Filter by modification date",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Return adjustments modified after this date/time",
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
        static Cin7CoreStockAdjustmentDataType recordType();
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
        return "stock-adjustments";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Cin7Core stock adjustments data provider - list and search stock adjustments";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for stock adjustments
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        hash<auto> params;

        # Build query parameters from search options
        if (search_options.ID) {
            params.ID = search_options.ID;
        }
        if (search_options.TaskID) {
            params.TaskID = search_options.TaskID;
        }
        if (search_options.Status) {
            params.Status = search_options.Status;
        }
        if (search_options.Location) {
            params.Location = search_options.Location;
        }
        if (search_options.ModifiedSince) {
            params.ModifiedSince = search_options.ModifiedSince;
        }
        if (search_options.Page) {
            params.Page = search_options.Page;
        } else {
            params.Page = 1;
        }
        if (search_options.Limit) {
            params.Limit = search_options.Limit;
        } else {
            params.Limit = DefaultPageSize;
        }

        @debug(log(LoggerLevel::DEBUG, "searchRecordsImpl: params=%y", http_mask_value(params)));

        hash<auto> response = doGet("/StockAdjustment", params);
        list<hash<auto>> records = response.StockAdjustmentList ?? ();

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace Cin7CoreDataProvider
