# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AssemblyAiDataProvider root class definition

/** AssemblyAiActions.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace AssemblyAiDataProvider {
#! Complete action registration, shared by initial and deferred discovery
public class AssemblyAiActions {
    public {
        #! Stable response contract for HTTP operations returning no body
        const EmptyResponseType = AbstractDataProviderType::get(NothingType);
    }
    #! Returns explicit action metadata for the requested application
    /** @param app application identity
        @return all schema actions and the submit-and-wait helper
    */
    static list<hash<DataProviderActionInfo>> getActionInfoList(string app = AppName) {
        list<hash<DataProviderActionInfo>> result = ();
        foreach RestSchemaActionSet set in (AssemblyAiSchema::getActionSets().iterator()) {
            result += getSetActionInfoList(set, app);
        }
        result += getTranscribeActionInfo(app);
        return result;
    }

    #! Returns the action definitions of one of the schema sets for the requested application
    private static list<hash<DataProviderActionInfo>> getSetActionInfoList(RestSchemaActionSet set, string app) {
        list<hash<DataProviderActionInfo>> result = ();
        foreach hash<DataProviderActionInfo> action in (set.getActionInfoList(app)) {
            # an output type built on first use comes from the callback
            if (!action.output_type && !action.get_output_type) {
                action.output_type = EmptyResponseType;
            }
            if (action.action == "create-chat-completion") {
                action.billing = <DataProviderBillingInfo>{"unit": "token"};
            } else if (set.getOperationEx(action.action).getMethod().upr() == "GET") {
                action.billing = <DataProviderBillingInfo>{"model": "included"};
            }
            result += action;
        }
        return result;
    }

    #! Returns the definition of the submit-and-wait helper action for the requested application
    private static hash<DataProviderActionInfo> getTranscribeActionInfo(string app) {
        return <DataProviderActionInfo>{
            "app": app, "action": "transcribe", "path": "/transcribe",
            "display_name": "Transcribe audio",
            "short_desc": "Submit an audio URL and wait for its completed transcript",
            "desc": "Transcribe recorded audio and return the completed result. Configure model routing, speakers, redaction, and analysis as needed. The polling interval and timeout control how long this action waits.",
            "action_code": DPAT_API, "mutates_state": True,
            "groups": ("Transcription",),
            "options": DataProviderActionCatalog::getActionOptionFromFields(
                AssemblyAiTranscribeDataProvider::requestType().getFields()),
            "output_type": AssemblyAiTranscribeDataProvider::responseType(),
        };
    }

    #! Registers the complete explicit action inventory
    /** The actions of each schema's set are registered in a list of their own, which the catalog publishes with the
        lock of the set's schema held, so that a type build of the schema in another thread waits for the walk
        instead of making it fail as busy (see
        @ref DataProvider::DataProvider::runRegistrationScope() "DataProvider::runRegistrationScope()"); a list that
        reached several schemas would take no lock.  If a list is refused, the actions of the lists before it stay
        registered; registering again registers the rest and keeps what is registered already, and the module's
        deferred registration is run again by the next read of the app if the refusal was transient (busy, or the
        thread stopped), or retained as the app's initialization failure otherwise

        @param app application identity
    */
    static registerActions(string app = AppName) [dom=PROCESS_CONTROL] {
        DataProvider::runRegistrationScope(sub () {
            foreach RestSchemaActionSet set in (AssemblyAiSchema::getActionSets().iterator()) {
                DataProviderActionCatalog::registerActions(getSetActionInfoList(set, app));
            }
            DataProviderActionCatalog::registerActions((getTranscribeActionInfo(app),));
        });
    }
}
}
