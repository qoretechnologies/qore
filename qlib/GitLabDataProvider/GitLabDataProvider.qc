# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GitLabDataProvider module definition

/*  GitLabDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the GitLabDataProvider module
public namespace GitLabDataProvider {
#! The root GitLab data provider
/** Exposes every action in @ref GitLabDataProvider::GitLabManifest "GitLabManifest" as a child provider,
    along with two hand-written actions (commit creation and project lookup) and
    the containers for polling events and record-based tables.
*/
public class GitLabDataProvider inherits RestSchemaActions::RestSchemaActionSetDataProvider {
    public {
        #! The application name
        /** The name the superseded TypeScript application registered, which is what existing workflows
            reference; it is deliberately not restyled to \c "GitLab".
        */
        const AppName = "Gitlab";

        #! The name of the child provider holding the polling event providers
        const EventsChildName = "events";

        #! The name of the child provider holding the record-based tables
        const TablesChildName = "tables";

        #! The action ID of the hand-written commit-creation action
        /** See @ref GitLabDataProvider::GitLabCreateCommitDataProvider "GitLabCreateCommitDataProvider".
        */
        const CreateCommitAction = "postApiV4ProjectsIdRepositoryCommits";

        #! The action ID of the hand-written project-lookup action
        /** Hand-written because no GitLab endpoint takes a URL; see
            @ref GitLabDataProvider::GitLabProjectIdByUrlDataProvider "GitLabProjectIdByUrlDataProvider".

            The ID is the one the superseded TypeScript application registered.
        */
        const ProjectIdByUrlAction = "get_project_id_by_url";

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "gitlab",
            "type": "GitLabDataProvider",
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "children_can_support_apis": True,
            "children_can_support_observers": True,
            "children_can_support_records": True,
        };

        #! Constructor options
        const ConstructorOptions = {
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The GitLab REST client to use",
                "type": AbstractDataProviderType::get(new Type("GitLabRestClient::GitLabRestClientIo")),
                "desc": "The `GitLabRestClientIo` object to use for API calls",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "Options for the GitLab REST client",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for the `GitLabRestClientIo` constructor; only used when a client is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "token": <DataProviderOptionInfo>{
                "display_name": "Access token",
                "short_desc": "A GitLab personal, project or group access token",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "A GitLab access token with the `api` scope, sent as a bearer token",
                "sensitive": True,
            },
            "hostname": <DataProviderOptionInfo>{
                "display_name": "GitLab hostname",
                "short_desc": "The GitLab instance to work against",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The base URL of the GitLab installation, ex: `https://gitlab.com` or "
                    "`https://gitlab.example.com`. The target URL is derived from this",
            },
        };
    }

    #! Creates the object from a REST client
    /** @param rest the GitLab REST client to use for API calls
    */
    constructor(*GitLabRestClient::GitLabRestClientIo rest)
            : RestSchemaActionSetDataProvider(GitLabSchema::getActionSet(), rest) {
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : RestSchemaActionSetDataProvider(GitLabSchema::getActionSet(),
            GitLabDataProvider::getRestClient(options)) {
    }

    #! Returns the data provider name
    string getName() {
        return "gitlab";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "GitLab data provider";
    }

    #! Returns the action IDs and the names of the events and tables containers
    private *list<string> getChildProviderNamesImpl() {
        return (RestSchemaActionSetDataProvider::getChildProviderNamesImpl() ?? ())
            + (CreateCommitAction, ProjectIdByUrlAction, EventsChildName, TablesChildName);
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    private *AbstractDataProvider getChildProviderImpl(string name) {
        if (name == TablesChildName) {
            return new RestSchemaTablesDataProvider(TablesChildName, GitLabSchema::getActionSet(),
                GitLabRecordTables::Tables, rest);
        }
        if (name == EventsChildName) {
            return new GitLabEventsDataProvider(cast<*GitLabRestClient::GitLabRestClientIo>(rest));
        }
        if (name == CreateCommitAction) {
            return new GitLabCreateCommitDataProvider(action_set,
                cast<*GitLabRestClient::GitLabRestClientIo>(rest));
        }
        if (name == ProjectIdByUrlAction) {
            return new GitLabProjectIdByUrlDataProvider(cast<*GitLabRestClient::GitLabRestClientIo>(rest));
        }
        return RestSchemaActionSetDataProvider::getChildProviderImpl(name);
    }

    #! Returns a REST client from the constructor options
    private static *GitLabRestClient::GitLabRestClientIo getRestClient(*hash<auto> options) {
        # validated here rather than through checkOptions(), which is an instance method and so is not
        # available while resolving the arguments of the base class constructor
        list<string> unknown = (map $1, keys options, !exists ConstructorOptions{$1}) ?? ();
        if (unknown) {
            throw "CONSTRUCTOR-ERROR", sprintf("unknown option(s) %s; known options: %y",
                DataProvider::AbstractDataProvider::getErrorNames(unknown), keys ConstructorOptions);
        }
        *hash<auto> copts = options;
        if (copts.restclient) {
            return copts.restclient;
        }
        hash<auto!> ropts = copts.restclient_options ?? {};
        if (copts.token.val()) {
            ropts.token = copts.token;
        }
        if (copts.hostname.val()) {
            ropts.hostname = copts.hostname;
        }
        if (ropts) {
            return new GitLabRestClientIo(ropts);
        }
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
