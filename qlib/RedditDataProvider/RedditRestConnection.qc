# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

public namespace RedditDataProvider {

#! Reddit's OAuth2 REST connection
public class RedditRestConnection inherits RestClient::RestConnection {
    public {
        const DefaultUrl = "redditrest://oauth.reddit.com";
        const UserAgent = "qore:RedditDataProvider:1.0";

        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("RedditDataProvider",
            "RedditRestConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Reddit",
            "short_desc": "Connect to the Reddit Data API",
            "desc": "Authorize a registered Reddit web application with its client ID and secret. "
                "Register the exact callback URL and select only the scopes required by your actions.",
            "cls": Class::forName("RedditRestConnection"),
            "auto_url": True,
            "schemes": {"redditrest": True},
            "base_scheme_map": {"https": "redditrest"},
            "required_options": "oauth2_client_id,oauth2_client_secret",
            "options": RestConnection::ConnectionScheme.options + {
                "user_agent": <ConnectionOptionInfo>{
                    "display_name": "User agent",
                    "short_desc": "Identifies the caller to Reddit",
                    "desc": "Set a descriptive User-Agent identifying your application and version.",
                    "type": "string",
                    "default_value": UserAgent,
                },
                "data": connection_option_override(RestConnection::ConnectionScheme.options."data", {
                    "default_value": "json",
                }),
                "oauth2_auth_url": connection_option_override(RestConnection::ConnectionScheme.options.oauth2_auth_url, {
                    "default_value": "https://www.reddit.com/api/v1/authorize",
                }),
                "oauth2_token_url": connection_option_override(RestConnection::ConnectionScheme.options.oauth2_token_url, {
                    "default_value": "https://www.reddit.com/api/v1/access_token",
                }),
                "oauth2_grant_type": connection_option_override(
                    RestConnection::ConnectionScheme.options.oauth2_grant_type, {
                        "default_value": "authorization_code",
                    }),
                "oauth2_token_use_basic_auth": connection_option_override(
                    RestConnection::ConnectionScheme.options.oauth2_token_use_basic_auth, {
                        "default_value": True,
                    }),
                "oauth2_auth_args": connection_option_override(
                    RestConnection::ConnectionScheme.options.oauth2_auth_args, {
                        "default_value": {"duration": "permanent"},
                    }),
                "oauth2_scopes": connection_option_override(RestConnection::ConnectionScheme.options.oauth2_scopes, {
                    "default_value": ("read",),
                }),
            },
        });
    }

    constructor(string name, string description, string url = DefaultUrl, hash<auto> attributes = {},
            hash<auto> options = {})
            : RestConnection(name, description, RestConnection::selectEndpointUrl(url, DefaultUrl, (DefaultUrl,), name),
                attributes, options) {
    }

    constructor(hash<auto> config, *hash<auto> attr)
            : RestConnection(config + {"url": RestConnection::selectEndpointUrl(config.url, DefaultUrl,
                (DefaultUrl,), config.name)}, attr) {
    }

    string getType() {
        return "redditrest";
    }

    *string getAppName() {
        return "Reddit";
    }

    bool hasDataProvider() {
        return True;
    }

    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # getAsync() makes the access check of the connection first
        return new RedditDataProvider(getAsync());
    }

    private setChildCapabilities() {
        children_can_support_apis = True;
    }

    *hash<auto> getConnectionOptions(*hash<auto> rtopts) {
        hash<auto> opts = RestConnection::getConnectionOptions(rtopts);
        string agent = (remove opts.user_agent) ?? UserAgent;
        opts.headers = (opts.headers ?? {}) + {"User-Agent": agent};
        return opts;
    }

    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }
}
}
