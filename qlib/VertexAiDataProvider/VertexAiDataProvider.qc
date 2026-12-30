# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore VertexAiDataProvider root class

/** VertexAiDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the VertexAiDataProvider module
public namespace VertexAiDataProvider {
#! Vertex AI root data provider
public class VertexAiDataProvider inherits VertexAiDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "vertex-ai",
            "type": "VertexAiDataProvider",
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "children_can_support_apis": True,
        };
    }

    private {
        const ChildMap = {
            "generate-content": Class::forName(
                "VertexAiDataProvider::VertexAiGenerateContentDataProvider"),
            "embed": Class::forName(
                "VertexAiDataProvider::VertexAiEmbedDataProvider"),
        };
    }

    constructor(*hash<auto> options) : VertexAiDataProviderCommon(options) {
    }

    string getName() {
        return ProviderInfo.name;
    }

    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (!cls) {
            # the paths of the generic data provider for REST connections, ex: "get", which a connection had before
            load_module("RestClientDataProvider");
            return getSignedProvider(create_object("RestClientDataProvider::RestClientDataProvider",
                getRestClient())
                .getChildProvider(name));
        }
        # forward state via a fresh constructor call
        *EnvReferenceGrant env_grant = grantEnvReferences();
        return cls.newObject(getRestClient(), project_id, region, sa_json_path, scopes, sa_json, model_locations,
            quota_project_id);
    }

    #! Returns the data provider for the action "Make an API call", whose requests need the access token, too
    private *AbstractDataProvider buildGenericApiCallChild() {
        return getSignedProvider(VertexAiDataProviderCommon::buildGenericApiCallChild());
    }

    #! Returns a data provider that makes the requests of the given one with the access token
    /** The data provider returned has the permission for the credential location if grantEnvReferences() hands it on
    */
    private *AbstractDataProvider getSignedProvider(*AbstractDataProvider provider) {
        *EnvReferenceGrant env_grant = grantEnvReferences();
        return provider
            ? new VertexAiGeneralRequestDataProvider(provider, getRestClient(), project_id, region, sa_json_path,
                scopes, sa_json, model_locations, quota_project_id)
            : NOTHING;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
