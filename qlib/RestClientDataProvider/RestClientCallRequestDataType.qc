# -*- mode: qore; indent-tabs-mode: nil -*-

/* RestCallRequestDataType.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestClientDataProvider module
public namespace RestClientDataProvider {
#! Constant type for REST call requests
public const RestClientCallRequestDataType = new RestClientCallRequestDataType();

#! Data type for REST call requests
public class RestClientCallRequestDataType inherits HashDataType {
    public {
        #! Per-call options accepted and applied to individual REST requests without mutating shared client state
        const PerCallOptions = {
            "allow_any_response": True,
            "assume_encoding": True,
            "content_encoding": True,
            "data": True,
            "encode_chars": True,
            "error_passthru": True,
            "max_redirects": True,
            "max_response_body_size": True,
            "pre_encoded_urls": True,
            "redirect_passthru": True,
            "send_encoding": True,
            # offered only by the "call" action; see RestClientCallWithMethodRequestDataType
            "send_once": True,
            "sensitive_headers": True,
            "timeout": True,
        };

        #! Previously-offered connection-level options that are no longer advertised in the schema but remain
        #! accepted for backward compatibility with saved requests (ignored with a warning at call time)
        const DeprecatedCallOptions = (
            map {$1.key: True},
                (RestConnection::ConnectionScheme.options - ("headers", "validator")).pairIterator(),
                $1.key !~ /swagger/ && $1.key !~ /ssl/ && $1.key !~ /openapi3/
                    && !PerCallOptions{$1.key}
        );
    }

    private {
        #! Field descriptions
        const Fields = {
            "body": {
                "display_name": "Body",
                "type": AutoType,
                "desc": "The message body",
            },
            "path": {
                "display_name": "URI path",
                "type": StringType,
                "desc": "The URI path",
                "default_value": "/",
            },
            "query_args": {
                "display_name": "Query arguments",
                "type": AutoHashOrNothingType,
                "short_desc": "Any query to include in the request",
                "desc": "Any query to include in the request; these will be added to the URI path in the request",
            },
            "hdr": {
                "display_name": "Headers",
                "type": AutoHashOrNothingType,
                "desc": "Any headers to include in the request",
                "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
            },
        } + (
            map {
                $1.key: ($1.value{"display_name", "short_desc", "desc", "allowed_values"} + {
                    "type": AbstractDataProviderTypeMap{$1.value.type == "auto" ? $1.value.type : "*" + $1.value.type},
                } + ($1.key == "max_response_body_size" ? {
                    "desc": $1.value.desc + "\n\nA value that is set for a call replaces the limit of the connection for "
                        "this call, also if it is larger or `0` (no limit).",
                } : NOTHING)),
            }, (RestConnection::ConnectionScheme.options - ("headers", "validator")).pairIterator(),
                PerCallOptions{$1.key}
        );
    }

    #! Creates the object
    constructor() {
        addQoreFields(getConstructorFields());
    }

    #! Validates the input value, also accepting previously-offered connection-level options for compatibility
    /** Deprecated connection-level options are no longer advertised in the schema; when present in a saved
        request, their values are scrubbed to @ref nothing while preserving the option names so the provider can
        log a single warning naming the ignored option(s) without ever exposing their values.
    */
    auto acceptsValue(auto input_value) {
        if (input_value.typeCode() != NT_HASH) {
            return HashDataType::acceptsValue(input_value);
        }
        *list<string> deprecated_keys;
        hash<auto> cleaned = input_value;
        foreach string key in (keys input_value) {
            if (DeprecatedCallOptions{key}) {
                push deprecated_keys, key;
                remove cleaned{key};
            }
        }
        auto rv = HashDataType::acceptsValue(cleaned);
        if (deprecated_keys && rv.typeCode() == NT_HASH) {
            foreach string key in (deprecated_keys) {
                rv{key} = NOTHING;
            }
        }
        return rv;
    }

    #! Returns fields to add
    private hash<auto> getConstructorFields() {
        return Fields;
    }
}
}
