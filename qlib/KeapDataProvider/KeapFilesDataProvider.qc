# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapFilesDataProvider.qc Keap files collection data provider

/*  KeapFilesDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! Keap files collection data provider
public class KeapFilesDataProvider inherits KeapDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "files",
            "desc": "Keap files data provider for listing and searching files",
            "type": "KeapFilesDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "file_id": <DataProviderOptionInfo>{
                "display_name": "File ID",
                "short_desc": "Get a specific file by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by file ID for single record lookup",
            },
            "contact_id": <DataProviderOptionInfo>{
                "display_name": "Contact ID",
                "short_desc": "Filter by contact ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter files by associated contact ID",
            },
            "permission": <DataProviderOptionInfo>{
                "display_name": "Permission",
                "short_desc": "Not used any more",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Only `BOTH` is possible, because Keap does not tell any more who owns a file; use `is_public` "
                    "for the public or the private files",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "USER", "desc": "Not possible: Keap does not tell who owns a file"},
                    <AllowedValueInfo>{"value": "COMPANY", "desc": "Not possible: Keap does not tell who owns a file"},
                    <AllowedValueInfo>{"value": "BOTH", "desc": "Both user and company files"},
                ),
            },
            "is_public": <DataProviderOptionInfo>{
                "display_name": "Is public",
                "short_desc": "Filter by public access",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "Filter files by public access (`True` for public files, `False` for private ones)",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };

        #! How the list is asked for and read
        /** @since KeapDataProvider 1.7
        */
        const ListInfo = <KeapListInfo>{
            "name": "files",
            "id_option": "file_id",
            "filters": {
                "contact_id": <KeapFilterInfo>{"name": "contact_id", "fields": ("contact_id",)},
                "is_public": <KeapFilterInfo>{"name": "is_public", "fields": ("is_public",)},
            },
        };

        #! Child provider map
        const ChildMap = {
            "upload": Class::forName("KeapUploadFileDataProvider"),
            "get": Class::forName("KeapGetFileDataProvider"),
            "delete": Class::forName("KeapDeleteFileDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest) : KeapDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "files";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Keap files data provider for listing and searching files";
    }

    #! Returns child provider names
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns a child provider by name
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new KeapFileDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # version 2 of the API does not tell who owns a file
        if (search_options.permission && search_options.permission != "BOTH") {
            throw "SEARCH-OPTION-ERROR", sprintf("Keap cannot list the files with the permission %y any more; use the "
                "option \"is_public\" for the public or the private files", search_options.permission);
        }
        return searchList(ListInfo, ListInfo.name, where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KeapDataProvider
