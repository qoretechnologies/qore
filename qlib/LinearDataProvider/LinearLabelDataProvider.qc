# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LinearDataProvider module definition

/*  LinearLabelDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the LinearDataProvider module
public namespace LinearDataProvider {

#! Linear single label data provider
public class LinearLabelDataProvider inherits LinearDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "LinearLabelDataProvider",
            "supports_read": True,
            "supports_update": True,
            "supports_delete": True,
            "has_record": True,
        };
    }

    private {
        #! The label ID
        string labelId;

        #! Record type
        static LinearLabelDataType recordType();

        #! Fields fetched by GetLabelQuery (LabelFieldsFragment), including nested object sub-fields
        const FetchedFields = {
            "id": True,
            "name": True,
            "description": True,
            "color": True,
            "team": {"id": True, "name": True, "key": True},
            "createdAt": True,
            "updatedAt": True,
        };
    }

    #! Creates the object
    constructor(LinearRestClient::LinearRestClientIo rest, string labelId) : LinearDataProviderBase(rest) {
        @assert(labelId.val(), "label ID cannot be empty");
        self.labelId = labelId;
    }

    #! Returns the provider name
    string getName() {
        return labelId;
    }

    #! Returns the provider description
    *string getDesc() {
        return sprintf("Linear label %s data provider", labelId);
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns the label record from the service, if there is one
    private *hash<auto> fetchRecord() {
        @debug(log(LoggerLevel::DEBUG, "fetchRecord: fetching label id=%y", labelId));
        hash<auto> data = doGraphQL(GetLabelQuery, {"id": labelId});
        @debug(log(LoggerLevel::DEBUG, "fetchRecord: label found=%y", exists data.issueLabel));
        return data.issueLabel ? normalizeRecord(data.issueLabel, recordType.getFields()) : NOTHING;
    }

    #! Searches for the label record (returns single record iterator)
    /** @throw WHERE-ERROR the condition has a field that is not fetched, or it cannot be evaluated
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearLabelDataProvider", True);
        return getFetchedRecordIterator(fetchRecord(), cond, search_options, recordType.getFields());
    }

    #! Updates the label
    /** @note When \a where_cond is non-empty, the label is fetched and checked client-side before sending the
        mutation; the label may change on the server between reading and updating.
    */
    private bool updateSingleRecordImpl(hash<auto> set, hash<auto> where_cond,
            *hash<auto> search_options) {
        @assert(set, "update data cannot be empty");
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearLabelDataProvider");
        *string id = cond
            ? getFittingId(labelId, fetchRecord(), cond, search_options, recordType.getFields())
            : labelId;
        if (!id) {
            return False;
        }
        @debug(log(LoggerLevel::DEBUG, "updateSingleRecordImpl: updating label id=%y fields=%y", id, keys set));
        hash<auto> data = doGraphQL(UpdateLabelMutation, {"id": id, "input": set});
        @assert(data.issueLabelUpdate, "issueLabelUpdate response cannot be null");
        if (!data.issueLabelUpdate.success) {
            throw "UPDATE-ERROR", "Failed to update label";
        }
        @debug(log(LoggerLevel::DEBUG, "updateSingleRecordImpl: label updated successfully"));
        return True;
    }

    #! Deletes the label
    /** @note When \a where_cond is non-empty, the label is fetched and checked client-side before sending the
        mutation; the label may change on the server between reading and deleting.
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearLabelDataProvider");
        *string id = cond
            ? getFittingId(labelId, fetchRecord(), cond, search_options, recordType.getFields())
            : labelId;
        if (!id) {
            return 0;
        }
        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: deleting label id=%y", id));
        hash<auto> data = doGraphQL(DeleteLabelMutation, {"id": id});
        @assert(data.issueLabelDelete, "issueLabelDelete response cannot be null");
        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: delete success=%y", data.issueLabelDelete.success));
        return data.issueLabelDelete.success ? 1 : 0;
    }

    #! Returns example data for the record type without making API calls
    private hash<auto> getExampleRecordDataImpl() {
        return generateExampleData(recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return cast<hash<DataProviderInfo>>(ProviderInfo + {
            "name": labelId,
            "desc": sprintf("Linear label %s", labelId),
        });
    }
}

} # namespace LinearDataProvider
