# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LinearDataProvider module definition

/*  LinearIssueDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Linear single issue data provider
public class LinearIssueDataProvider inherits LinearDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "LinearIssueDataProvider",
            "supports_read": True,
            "supports_update": True,
            "supports_delete": True,
            "supports_children": True,
            "has_record": True,
            "children_can_support_records": True,
        };

        #! Child provider map
        const ChildMap = {
            "comments": Class::forName("LinearCommentsDataProvider"),
        };
    }

    private {
        #! The issue ID
        string issueId;

        #! Record type
        static LinearIssueDataType recordType();

        #! Fields fetched by GetIssueQuery (IssueFieldsFragment), including nested object sub-fields
        const FetchedFields = {
            "id": True,
            "identifier": True,
            "title": True,
            "description": True,
            "priority": True,
            "estimate": True,
            "url": True,
            "state": {"id": True, "name": True, "type": True},
            "assignee": {"id": True, "name": True, "email": True},
            "team": {"id": True, "name": True, "key": True},
            "project": {"id": True, "name": True},
            "cycle": {"id": True, "name": True, "number": True},
            "labels": True,
            "parent": {"id": True, "identifier": True},
            "createdAt": True,
            "updatedAt": True,
            "archivedAt": True,
            # Derived from fetched nested objects (state.id, assignee.id, team.id, project.id, cycle.id)
            "stateId": True,
            "assigneeId": True,
            "teamId": True,
            "projectId": True,
            "cycleId": True,
        };
    }

    #! Creates the object
    constructor(LinearRestClient::LinearRestClientIo rest, string issueId) : LinearDataProviderBase(rest) {
        @assert(issueId.val(), "issue ID cannot be empty");
        self.issueId = issueId;
    }

    #! Returns the provider name
    string getName() {
        return issueId;
    }

    #! Returns the provider description
    *string getDesc() {
        return sprintf("Linear issue %s data provider", issueId);
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns child provider names
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns a child provider by name
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest, issueId);
        }
    }

    #! Returns the issue record from the service, if there is one
    private *hash<auto> fetchRecord() {
        @debug(log(LoggerLevel::DEBUG, "fetchRecord: fetching issue id=%y", issueId));
        hash<auto> data = doGraphQL(GetIssueQuery, {"id": issueId});
        @debug(log(LoggerLevel::DEBUG, "fetchRecord: issue found=%y", exists data.issue));
        if (!data.issue) {
            return;
        }
        hash<auto> rec = normalizeRecord(data.issue, recordType.getFields());
        if (!exists rec.stateId && exists rec.state.id) {
            rec.stateId = rec.state.id;
        }
        if (!exists rec.assigneeId && exists rec.assignee.id) {
            rec.assigneeId = rec.assignee.id;
        }
        if (!exists rec.teamId && exists rec.team.id) {
            rec.teamId = rec.team.id;
        }
        if (!exists rec.projectId && exists rec.project.id) {
            rec.projectId = rec.project.id;
        }
        if (!exists rec.cycleId && exists rec.cycle.id) {
            rec.cycleId = rec.cycle.id;
        }
        return rec;
    }

    #! Searches for the issue record (returns single record iterator)
    /** @throw WHERE-ERROR the condition has a field that is not fetched, or it cannot be evaluated
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearIssueDataProvider", True);
        return getFetchedRecordIterator(fetchRecord(), cond, search_options, recordType.getFields());
    }

    #! Updates the issue
    /** @note When \a where_cond is non-empty, the issue is fetched and checked client-side before sending the
        mutation; the issue may change on the server between reading and updating.
    */
    private bool updateSingleRecordImpl(hash<auto> set, hash<auto> where_cond,
            *hash<auto> search_options) {
        @assert(set, "update data cannot be empty");
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearIssueDataProvider");
        *string id = cond
            ? getFittingId(issueId, fetchRecord(), cond, search_options, recordType.getFields())
            : issueId;
        if (!id) {
            return False;
        }
        @debug(log(LoggerLevel::DEBUG, "updateSingleRecordImpl: updating issue id=%y fields=%y", id, keys set));
        hash<auto> data = doGraphQL(UpdateIssueMutation, {"id": id, "input": set});
        @assert(data.issueUpdate, "issueUpdate response cannot be null");
        if (!data.issueUpdate.success) {
            throw "UPDATE-ERROR", "Failed to update issue";
        }
        @debug(log(LoggerLevel::DEBUG, "updateSingleRecordImpl: issue updated successfully"));
        return True;
    }

    #! Archives (soft-deletes) the issue
    /** @note When \a where_cond is non-empty, the issue is fetched and checked client-side before sending the
        mutation; the issue may change on the server between reading and archiving.
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        *DataProviderCondition cond = prepareCondition(where_cond, FetchedFields, recordType.getFields(),
            "LinearIssueDataProvider");
        *string id = cond
            ? getFittingId(issueId, fetchRecord(), cond, search_options, recordType.getFields())
            : issueId;
        if (!id) {
            return 0;
        }
        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: archiving issue id=%y", id));
        hash<auto> data = doGraphQL(ArchiveIssueMutation, {"id": id});
        @assert(data.issueArchive, "issueArchive response cannot be null");
        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: archive success=%y", data.issueArchive.success));
        return data.issueArchive.success ? 1 : 0;
    }

    #! Returns example data for the record type without making API calls
    private hash<auto> getExampleRecordDataImpl() {
        return generateExampleData(recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return cast<hash<DataProviderInfo>>(ProviderInfo + {
            "name": issueId,
            "desc": sprintf("Linear issue %s", issueId),
        });
    }
}

} # namespace LinearDataProvider
