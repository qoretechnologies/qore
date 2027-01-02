# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JotformDataProvider module definition

/*  JotformSubmissionDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JotformDataProvider module
public namespace JotformDataProvider {

#! JotForm single submission data provider
/** @note JotForm submission updates use form-encoded POST requests that cannot clear a field to empty; passing
    @ref nothing or @ref NULL for a field in an update raises \c JOTFORM-UPDATE-ERROR before sending any request.
*/
public class JotformSubmissionDataProvider inherits JotformDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "submission",
            "desc": "JotForm single submission data provider",
            "type": "JotformSubmissionDataProvider",
            "supports_read": True,
            "supports_update": True,
            "supports_delete": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions + {
            "submissionID": <DataProviderOptionInfo>{
                "display_name": "Submission ID",
                "short_desc": "The submission ID",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The ID of the submission",
                "required": True,
            },
        };
    }

    private {
        #! The submission ID
        string submissionID;

        #! Record type
        static JotformSubmissionDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(JotformRestClient::JotformRestClientIo rest, string submissionID) : JotformDataProviderBase(rest) {
        @assert(submissionID.val(), "submission ID cannot be empty");
        self.submissionID = submissionID;
    }

    #! Creates the object with a connection
    constructor(JotformRestClient::JotformRestConnection conn, string submissionID) : JotformDataProviderBase(conn) {
        @assert(submissionID.val(), "submission ID cannot be empty");
        self.submissionID = submissionID;
    }

    #! Returns the provider name
    string getName() {
        return submissionID;
    }

    #! Returns the provider description
    *string getDesc() {
        return sprintf("JotForm submission %s", submissionID);
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns the record type for update operations
    private *hash<string, AbstractDataField> getUpdateRecordTypeImpl(*hash<auto> search_options) {
        return (new JotformSubmissionUpdateDataType()).getFields();
    }

    #! Searches for the submission (returns single record)
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        hash<auto> response = doGet(sprintf("/submission/%s", submissionID));
        list<hash<auto>> records;
        if (response.content) {
            records = (response.content,);
        }
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            recordType.getFields());
    }

    #! Checks the condition of an update or a delete and resolves its template references
    /** @param where_cond the condition

        @return the prepared condition, or @ref nothing if there is no condition

        @throw WHERE-ERROR the condition cannot be evaluated (see
        @ref DataProvider::DataProviderCondition::prepare() "DataProviderCondition::prepare()")
    */
    private static *DataProviderCondition prepareCondition(*hash<auto> where_cond) {
        return DataProviderCondition::prepare(where_cond, recordType.getFields());
    }

    #! Returns the submission as the service has it
    /** @return the submission, or @ref nothing if the service returned none

        @throw JOTFORM-ERROR the service returned a submission with another ID, or without one; it must not be compared
        or used for the submission that is changed
    */
    private *hash<auto> getSubmission() {
        *hash<auto> submission = doGet(sprintf("/submission/%s", submissionID)).content;
        if (submission && (!exists submission.id || string(submission.id) != submissionID)) {
            throw "JOTFORM-ERROR", "the service returned a submission with another ID than the requested one; nothing "
                "has been changed";
        }
        return submission;
    }

    #! Returns @ref True if the submission read from the service fits the condition
    /** @param submission the submission
        @param cond the prepared condition

        @return @ref True if there is a submission and it fits

        @throw WHERE-ERROR the condition has a key that the submission does not have in \c answers (see
        checkAnswerKeys())
    */
    private static bool fitsCondition(*hash<auto> submission, DataProviderCondition cond) {
        if (!submission) {
            return False;
        }
        JotformSubmissionDataProvider::checkAnswerKeys(submission, cond);
        return cond.fits(submission);
    }

    #! Refuses a condition with a key that the submission does not have in \c answers and that would fit without it
    /** The keys in \c answers have no declaration, so a key that does not exist could be a spelling error, and a
        condition for "no value", or one with an operator, could fit every submission.  Only a comparison with a value
        and without an operator is accepted with such a key, as it fits no submission.  The service omits the key
        \c answer of a question without an answer, so this key is accepted for each question that the submission has.
    */
    private static checkAnswerKeys(hash<auto> submission, DataProviderCondition cond) {
        # the terms of an expression can be negated
        bool expression = cond.getCondition().hasKey("exp");
        foreach hash<DataProviderConditionTerm> term in (cond.getComparisons()) {
            if (term.path.size() < 2 || term.path[0] != "answers" || (exists term.arg && !expression)) {
                continue;
            }
            auto val = submission.answers;
            foreach string key in (term.path[1..]) {
                if (val.typeCode() != NT_HASH || !val.hasKey(key)) {
                    # "answers", the question ID, "answer"
                    if (val.typeCode() == NT_HASH && term.path.size() == 3 && $# == 1 && key == "answer") {
                        break;
                    }
                    throw "WHERE-ERROR", sprintf("field %y: the submission has no key %y there, so the condition "
                        "cannot be evaluated", term.field, key);
                }
                val = val{key};
            }
        }
    }

    #! Updates the submission
    /** @param set the fields to update
        @param where_cond optional search condition; if provided, the submission is read and matched before updating
        @param search_options optional search options used when evaluating \a where_cond

        @return the number of records updated (0 or 1)

        @throw JOTFORM-UPDATE-ERROR if a field in \a set has value @ref nothing or @ref NULL
        @throw WHERE-ERROR if \a where_cond cannot be evaluated
        @throw JOTFORM-ERROR if the service returns a submission with a different ID

        @note When \a where_cond is given, the submission is fetched and checked client-side before sending the update;
        the submission may change on the server between reading and updating. A condition that cannot be evaluated is
        refused with \c WHERE-ERROR before any request is made (see
        @ref DataProvider::DataProviderCondition::prepare() "DataProviderCondition::prepare()"); this includes keys
        with a dot inside \c answers, such as the row labels of a table. Nested hashes are allowed only in \c answers;
        @ref nothing as the value of a key that the submission does not have there is refused after the submission has
        been read and before the update, except for the key \c answer of a question of the submission.

        The submission must have the requested ID in the service's response; otherwise \c JOTFORM-ERROR is raised and
        nothing is changed.

        JotForm expects submission data in form-encoded format with keys like:
        - submission[qid] for simple fields
        - submission[qid_first], submission[qid_last] for composite fields

        @see https://api.jotform.com/docs/#post-submission-id
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        foreach hash<auto> i in (set.pairIterator()) {
            if (!exists i.value || i.value.typeCode() == NT_NULL) {
                throw "JOTFORM-UPDATE-ERROR", sprintf("field %y cannot be set to empty in a JotForm submission "
                    "update", i.key);
            }
        }
        *DataProviderCondition cond = prepareCondition(where_cond);
        @debug(log(LoggerLevel::DEBUG, "updateRecordsImpl: updating submission %s with raw data: %y", submissionID,
            http_mask_value(set)));

        # Get formID from the submission to transform field names (and verify where_cond if provided)
        *hash<auto> submission = getSubmission();
        if (cond && !fitsCondition(submission, cond)) {
            return 0;
        }
        string form_id = submission.form_id;
        @assert(form_id.val(), "Could not determine form ID for submission");

        # Transform to JotForm's expected format: submission[qid_subfield] = value
        hash<auto> transformed_data = transformSubmissionData(set, form_id);

        @debug(log(LoggerLevel::DEBUG, "updateRecordsImpl: transformed data: %y", http_mask_value(transformed_data)));

        # JotForm requires form-encoded POST for submissions, not JSON
        hash<auto> response = doPostFormEncoded(sprintf("/submission/%s", submissionID), transformed_data);

        @debug(log(LoggerLevel::DEBUG, "updateRecordsImpl: update complete, response=%y", http_mask_value(response)));
        return 1;
    }

    #! Updates the single submission
    /** @param set the fields to update
        @param where_cond search condition; if non-empty, the submission is read and matched before updating
        @param search_options optional search options used when evaluating \a where_cond

        @return True if the record was updated, False if \a where_cond did not match

        @note When \a where_cond is non-empty, the submission is fetched and checked client-side before sending the
        update; the submission may change on the server between reading and updating.
    */
    private bool updateSingleRecordImpl(hash<auto> set, hash<auto> where_cond, *hash<auto> search_options) {
        return updateRecordsImpl(set, where_cond, search_options) == 1;
    }

    #! Deletes the submission
    /** @param where_cond optional search condition; if provided, the submission is read and matched before deleting
        @param search_options optional search options used when evaluating \a where_cond

        @return the number of records deleted (0 or 1)

        @note When \a where_cond is given, the submission is fetched and checked client-side before sending the delete;
        the submission may change on the server between reading and deleting. Conditions are checked as with
        updateRecordsImpl().
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        *DataProviderCondition cond = prepareCondition(where_cond);
        if (cond && !fitsCondition(getSubmission(), cond)) {
            return 0;
        }
        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: deleting submission %s", submissionID));

        hash<auto> response = doDelete(sprintf("/submission/%s", submissionID));

        @debug(log(LoggerLevel::DEBUG, "deleteRecordsImpl: delete complete, response=%y", http_mask_value(response)));
        return 1;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace JotformDataProvider
