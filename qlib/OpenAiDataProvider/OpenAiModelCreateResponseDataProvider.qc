# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpenAiDataProvider module definition

/* OpenAiModelCreateResponseDataProvider.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OpenAiDataProvider module
public namespace OpenAiDataProvider {
#! The OpenAi data provider class
public class OpenAiModelCreateResponseDataProvider inherits OpenAiDataProviderCommon {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create-response",
            "type": "OpenAiModelCreateResponseDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = OpenAiModelCreateResponseRequestDataType;

        #! Response type
        const ResponseType = OpenAiModelCreateResponseResponseDataType;
    }

    private {
        #! Model info
        hash<auto> model;
    }

    #! Creates the object from the arguments
    constructor(*RestClientIo::RestClientIo rest) : OpenAiDataProviderCommon(rest) {
    }

    #! Creates the object from the arguments
    constructor(*RestClientIo::RestClientIo rest, hash<auto> model) : OpenAiDataProviderCommon(rest) {
        self.model = model;
    }

    #! Returns the data provider name
    string getName() {
        return "create-response";
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        hash<auto> ctx_info = {};
        *OpenAiConversationContextStore ctx_store = getConversationContextStore();
        req = prepareRequest(req, model, ctx_store, \ctx_info);
        *hash<auto> ctx = ctx_info.ctx;
        *string ctx_key = ctx_info.ctx_key;
        hash<auto> rv = doRestCommand("POST", "responses", req).body;
        if (rv.output) {
            rv.output_text = getOutputText(rv.output);
            rv.tool_calls = getToolCalls(rv.output);
            rv.tool_results = getToolResults(rv.output);
        }
        if (rv.id) {
            hash<auto> new_ctx();
            new_ctx.previous_response_id = rv.id;
            *string conv_id = OpenAiDataProviderCommon::getResponseConversationId(rv)
                ?? (ctx ? ctx.conversation_id : NOTHING);
            if (conv_id) {
                new_ctx.conversation_id = conv_id;
            }
            *hash<auto> metadata = ctx ? (ctx.metadata ?? req.metadata) : req.metadata;
            if (metadata) {
                new_ctx.metadata = metadata;
            }
            rv.conversation_context = new_ctx;
            if (ctx_key && ctx_store) {
                ctx_store.saveContext(ctx_key, new_ctx);
            }
        }
        return rv;
    }

    #! Processes input in a request
    private static auto getInput(hash<auto> input) {
        auto rv = input.firstValue();
        # the wrapper key carries the discriminator for non-message input items; the API requires it on the wire
        if (input.firstKey() == OpenAiModelInputDataType::FunctionCallOutputKey) {
            return rv + {"type": OpenAiModelInputDataType::FunctionCallOutputKey};
        }
        if (rv.content) {
            rv.content = map getContent($1), rv.content;
            if (rv.content.lsize() == 1 && (rv.content[0].typeCode() == NT_STRING)) {
                rv.content = rv.content[0];
            }
        }
        return rv;
    }

    #! Prepares a response request for submission
    static hash<auto> prepareRequest(auto req, *hash<auto> model, *OpenAiConversationContextStore ctx_store,
            *reference<hash<auto>> ctx_info) {
        # a caller's request may be narrowed (ex: hash<string, list<hash<string, string>>>), and setting the model
        # or the converted input would throw
        hash<auto!> rv = req;
        *hash<auto> ctx = rv.conversation_context;
        *string ctx_key = rv.conversation_key;
        if (!ctx && ctx_key && ctx_store) {
            ctx = ctx_store.loadContext(ctx_key);
            if (ctx) {
                rv.conversation_context = ctx;
            }
        }
        if (rv.input) {
            validateInput(rv.input);
            rv.input = map getInput($1), rv.input;
            if (rv.input.lsize() == 1 && (rv.input[0].typeCode() == NT_STRING)) {
                rv.input = rv.input[0];
            }
        }
        if (rv.tools) {
            rv.tools = map getTool($1), rv.tools;
        }
        if (model) {
            rv.model = model.id;
        }
        if (ctx) {
            if (!rv.previous_response_id && ctx.previous_response_id) {
                rv.previous_response_id = ctx.previous_response_id;
            }
            remove rv.conversation_context;
        }
        if (ctx_key) {
            remove rv.conversation_key;
        }
        if (exists ctx_info) {
            ctx_info = {
                "ctx": ctx,
                "ctx_key": ctx_key,
            };
        }
        return rv;
    }

    #! Validates input content before normalization
    static validateInput(auto input) {
        if (input.typeCode() != NT_LIST) {
            return;
        }
        foreach auto item in (input) {
            if (item.typeCode() != NT_HASH) {
                continue;
            }
            auto iv = item.firstValue();
            if (!iv.content || iv.content.typeCode() != NT_LIST) {
                continue;
            }
            foreach auto content in (iv.content) {
                if (content.typeCode() != NT_HASH) {
                    continue;
                }
                OpenAiModelInputItemContentDataType::validateContent(content);
            }
        }
    }

    #! Processes content in a request
    private static auto getContent(hash<auto> content) {
        if (content.file && (!content.type || content.type == "input_text")) {
            string mime_type = content.file.mime_type ?? MimeTypePdf;
            return {
                "type": "input_file",
                "file_data": "data:" + mime_type + ";base64," + content.file.content,
                "filename": content.file.name,
            };
        }
        if (content.type) {
            switch (content.type) {
                case "input_text":
                    return {
                        "type": "input_text",
                        "text": content.text,
                    };
                case "input_image": {
                    hash<auto> rv = {
                        "type": "input_image",
                        "detail": content.detail ?? "auto",
                    };
                    if (content.image_url) {
                        rv.image_url = content.image_url;
                    }
                    if (content.file_id) {
                        rv.file_id = content.file_id;
                    }
                    if (!rv.image_url && !rv.file_id) {
                        throw "INVALID-REQUEST", "input_image content requires image_url or file_id";
                    }
                    return rv;
                }
                case "input_audio": {
                    if (!content.audio || !content.audio.val() || !content.format || !content.format.val()) {
                        throw "INVALID-REQUEST", "input_audio content requires audio data and format";
                    }
                    hash<auto> rv = {
                        "type": "input_audio",
                        "format": content.format,
                        "audio": content.audio,
                    };
                    return rv;
                }
                case "input_file": {
                    hash<auto> rv = {
                        "type": "input_file",
                    };
                    if (content.file_id) {
                        rv.file_id = content.file_id;
                    }
                    if (content.file_data) {
                        rv.file_data = content.file_data;
                    }
                    if (content.filename) {
                        rv.filename = content.filename;
                    }
                    if (!rv.file_id && !rv.file_data) {
                        throw "INVALID-REQUEST", "input_file content requires file_id or file_data";
                    }
                    return rv;
                }
                default:
                    throw "INVALID-REQUEST", sprintf("unsupported input content type: %y", content.type);
            }
        }
        if (content.text) {
            return {
                "type": "input_text",
                "text": content.text,
            };
        }
        if (content.image_url || content.file_id) {
            hash<auto> rv = {
                "type": "input_image",
                "detail": content.detail ?? "auto",
            };
            if (content.image_url) {
                rv.image_url = content.image_url;
            }
            if (content.file_id) {
                rv.file_id = content.file_id;
            }
            return rv;
        }
        if (content.audio) {
            if (!content.format || !content.format.val()) {
                throw "INVALID-REQUEST", "input_audio content requires audio format";
            }
            return {
                "type": "input_audio",
                "audio": content.audio,
                "format": content.format,
            };
        }
        return content.firstValue();
    }

    #! Processes tools in a response request
    /** a tool is a hash with one key giving the tool kind; the API takes the value of that key.  The \c filters of a
        file search tool are unwrapped with getFilter()
    */
    private static hash<auto> getTool(hash<auto> tool) {
        # the tool may be narrowed (ex: hash<string, hash<string, string>>), so the converted filter is set in a
        # hash<auto!> local
        hash<auto!> rv = tool.firstValue();
        if (rv.filters) {
            rv.filters = getFilter(rv.filters);
        }
        return rv;
    }

    #! Processes a file search tool filter in a response request
    /** a filter is a hash with one key, \c comparison or \c compound, giving the filter kind; the API takes the
        value of that key, and the operator of a compound filter, given as \c operator, in its \c type field.  The
        filters of a compound filter are processed in the same way

        @throw INVALID-REQUEST the filter is not a hash with exactly one of the keys \c comparison or \c compound
    */
    private static hash<auto> getFilter(auto filter) {
        if (filter.typeCode() != NT_HASH || filter.size() != 1
            || (filter.firstKey() != "comparison" && filter.firstKey() != "compound")
            || filter.firstValue().typeCode() != NT_HASH) {
            throw "INVALID-REQUEST", sprintf("a file search filter must be a hash with one key, \"comparison\" or "
                "\"compound\", whose value is a hash; got: %y", filter);
        }
        # the filter may be narrowed (ex: hash<string, string>), so the converted values are set in a hash<auto!>
        # local
        hash<auto!> rv = filter.firstValue();
        if (filter.firstKey() == "compound") {
            if (exists rv.operator) {
                rv.type = remove rv.operator;
            }
            if (rv.filters) {
                rv.filters = map getFilter($1), rv.filters;
            }
        }
        return rv;
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider
    */
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message
    */
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns output text for the output
    *string getOutputText(list<auto> output) {
        string rv;
        foreach hash<auto> h0 in (output) {
            if (h0.text) {
                if (rv.val()) {
                    rv += "\n\n";
                }
                rv += h0.text;
                continue;
            }
            foreach hash<auto> h1 in (h0.content) {
                if (h1.text) {
                    if (rv.val()) {
                        rv += "\n\n";
                    }
                    rv += h1.text;
                }
            }
        }
        return rv;
    }

    #! Returns tool call output items
    *list<hash<auto>> getToolCalls(list<auto> output) {
        list<hash<auto>> rv = ();
        foreach hash<auto> h0 in (output) {
            if (h0.type == "tool_call") {
                rv += h0;
            }
        }
        return rv;
    }

    #! Returns tool result output items
    *list<hash<auto>> getToolResults(list<auto> output) {
        list<hash<auto>> rv = ();
        foreach hash<auto> h0 in (output) {
            if (h0.type == "tool_result") {
                rv += h0;
            }
        }
        return rv;
    }
}

public class OpenAiModelInputItemContentDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Content type",
                "short_desc": "The content type for the input item",
                "desc": "The content type for the input item",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Text",
                        "value": "input_text",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Image",
                        "value": "input_image",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Audio",
                        "value": "input_audio",
                    },
                    <AllowedValueInfo>{
                        "display_name": "File",
                        "value": "input_file",
                    },
                ),
                "default_value": "input_text",
            },
            "text": {
                "display_name": "Text",
                "short_desc": "The text content of the input item",
                "desc": "The text content of the input item",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "image_url": {
                "display_name": "Image URL",
                "short_desc": "URL or data URL for the image input",
                "desc": "URL or data URL for the image input (supported types: jpeg, jpg, png, gif, webp)",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "file_id": {
                "display_name": "File ID",
                "short_desc": "File ID for the image or file input",
                "desc": "File ID for the image or file input",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "detail": {
                "display_name": "Image detail",
                "short_desc": "Detail level for image input",
                "desc": "Detail level for image input",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Auto",
                        "value": "auto",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Low",
                        "value": "low",
                    },
                    <AllowedValueInfo>{
                        "display_name": "High",
                        "value": "high",
                    },
                ),
            },
            "audio": {
                "display_name": "Audio data",
                "short_desc": "Base64-encoded audio data",
                "desc": "Base64-encoded audio data",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "format": {
                "display_name": "Audio format",
                "short_desc": "Audio format for input audio",
                "desc": "Audio format for input audio",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "WAV",
                        "value": "wav",
                    },
                    <AllowedValueInfo>{
                        "display_name": "MP3",
                        "value": "mp3",
                    },
                ),
                "allowed_values_creatable": True,
            },
            "file_data": {
                "display_name": "File data",
                "short_desc": "Data URL or base64 content for file input",
                "desc": "Data URL or base64 content for file input",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "filename": {
                "display_name": "Filename",
                "short_desc": "Filename for file input",
                "desc": "Filename for file input",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "file": {
                "display_name": "File input",
                "short_desc": "File input to the model, used to generate a response",
                "desc": "File input to the model, used to generate a response",
                "type": new FileOrNothingDataType({"accept": MimeTypePdf}),
            },
        };
    }

    #! Validates a single content item
    static validateContent(hash<auto> content) {
        if (!content.type) {
            return;
        }
        hash<string, bool> valid_types = {
            "input_text": True,
            "input_image": True,
            "input_audio": True,
            "input_file": True,
        };
        if (!exists valid_types{content.type}) {
            throw "INVALID-REQUEST", sprintf("unsupported input content type: %y", content.type);
        }
        switch (content.type) {
            case "input_image":
                if (!content.image_url && !content.file_id) {
                    throw "INVALID-REQUEST", "input_image content requires image_url or file_id";
                }
                if (content.detail) {
                    hash<string, bool> valid_details = {
                        "auto": True,
                        "low": True,
                        "high": True,
                    };
                    if (!exists valid_details{content.detail}) {
                        throw "INVALID-REQUEST", sprintf("unsupported image detail value: %y", content.detail);
                    }
                }
                break;
            case "input_audio":
                if (!content.audio || !content.audio.val() || !content.format || !content.format.val()) {
                    throw "INVALID-REQUEST", "input_audio content requires audio data and format";
                }
                break;
            case "input_file":
                if (!content.file_id && !content.file_data) {
                    throw "INVALID-REQUEST", "input_file content requires file_id or file_data";
                }
                break;
        }
    }

    #! Returns the value if the value can be assigned to the type
    auto acceptsValue(auto value) {
        value = HashDataType::acceptsValue(value);
        if (value) {
            validateContent(value);
        }
        return value;
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelInputItemContent") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelInputItemContentDataType = new OpenAiModelInputItemContentDataType();

public class OpenAiModelInputItemDataType inherits HashDataType {
    public {
        const Fields = {
            "content": {
                "display_name": "Content",
                "short_desc": "Text, image, or audio input to the model, used to generate a response",
                "desc": "Text, image, or audio input to the model, used to generate a response. Can also contain "
                    "previous assistant responses",
                "type": new SoftListDataType("ContentList", OpenAiModelInputItemContentDataType),
            },
            "role": {
                "display_name": "Role",
                "short_desc": "The role of the message input",
                "desc": "The role of the message input",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "User",
                        "value": "user",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Assistant",
                        "value": "assistant",
                    },
                    <AllowedValueInfo>{
                        "display_name": "System",
                        "value": "system",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Developer",
                        "value": "developer",
                    },
                ),
                "default_value": "user",
            },
            "type": {
                "display_name": "Type",
                "short_desc": "The type of the message input",
                "desc": "The type of the message input",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Message",
                        "value": "message",
                    },
                ),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelInputItem") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelInputItemDataType = new OpenAiModelInputItemDataType();

#! The output of a function tool call, submitted as an input item on a follow-up request
/** This is the Responses API replacement for the retired Assistants API \c submit_tool_outputs endpoint: after
    a response returns a \c function_call output item, the result of running that function is sent back as a
    \c function_call_output input item on a follow-up request that sets \c previous_response_id (or reuses the same
    \c conversation).

    @since OpenAiDataProvider 1.6
*/
public class OpenAiModelFunctionCallOutputDataType inherits HashDataType {
    public {
        #! The maximum length of a string \c output value accepted by the API
        const MaxOutputLength = 10485760;

        #! fields
        const Fields = {
            "call_id": {
                "display_name": "Call ID",
                "short_desc": "The unique ID of the function tool call generated by the model",
                "desc": "The unique ID of the function tool call generated by the model; take this from the "
                    "`call_id` of the corresponding `function_call` output item",
                "type": AbstractDataProviderTypeMap."string",
                "example_value": "call_abc123",
            },
            "output": {
                "display_name": "Output",
                "short_desc": "The output of the function tool call",
                "desc": sprintf("The output of the function tool call, as either:\n\n"
                    "- a string, normally a JSON string, of at most `%d` characters\n"
                    "- a list of content parts (text, image, or file), each a hash with a `type` key",
                    MaxOutputLength),
                "type": AbstractDataProviderTypeMap."any",
                "example_value": "{\"answer\": 5}",
            },
            "id": {
                "display_name": "Item ID",
                "short_desc": "The unique ID of the function tool call output",
                "desc": "The unique ID of the function tool call output; populated when the item is returned by "
                    "the API and not normally set by the caller",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "name": {
                "display_name": "Tool name",
                "short_desc": "The name of the tool that produced the output",
                "desc": "The name of the tool that produced the output",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "status": {
                "display_name": "Status",
                "short_desc": "The status of the function tool call output",
                "desc": "The status of the function tool call output",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "In progress",
                        "short_desc": "The output is still being produced",
                        "desc": "The output is still being produced",
                        "value": "in_progress",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Completed",
                        "short_desc": "The output is complete",
                        "desc": "The output is complete",
                        "value": "completed",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Incomplete",
                        "short_desc": "The output could not be completed",
                        "desc": "The output could not be completed",
                        "value": "incomplete",
                    },
                ),
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType("OpenAiModelFunctionCallOutput") {
        addQoreFields(Fields);
    }
}

#! Function tool call output type constant
/** @since OpenAiDataProvider 1.6
*/
public const OpenAiModelFunctionCallOutputDataType = new OpenAiModelFunctionCallOutputDataType();

public class OpenAiModelInputDataType inherits HashDataType {
    public {
        #! The wrapper key identifying a function tool call output input item
        /** @since OpenAiDataProvider 1.6
        */
        const FunctionCallOutputKey = "function_call_output";

        const Fields = {
            "input_item": {
                "display_name": "Input item",
                "short_desc": "The input item to the model",
                "desc": "The input item to the model",
                # this key is one of three mutually-exclusive alternatives, so it must be optional; an input
                # element carries exactly one of "input_item", "function_call_output" or "text"
                "type": OpenAiModelInputItemDataType.getOrNothingType(),
            },
            FunctionCallOutputKey: {
                "display_name": "Function call output",
                "short_desc": "The output of a function tool call requested by a previous response",
                "desc": "The output of a function tool call requested by a previous response.\n\n"
                    "Use this to return function results to the model on a follow-up request that sets "
                    "`previous_response_id` or reuses the same `conversation`; this replaces the deprecated "
                    "Assistants API `submit_tool_outputs` endpoint",
                "type": OpenAiModelFunctionCallOutputDataType.getOrNothingType(),
                "attr": {
                    "exclusive_with": ("input_item", "text"),
                },
            },
            "text": {
                "display_name": "Text input",
                "short_desc": "Text input to the model, used to generate a response",
                "desc": "Text input to the model, used to generate a response",
                "type": AbstractDataProviderTypeMap."*string",
                "attr": {
                    "exclusive_with": ("file", "fileref"),
                },
            },
            /*
            "fileref": {
                "display_name": "File Reference",
                "short_desc": "A reference to a stored file of an image, used to generate a response",
                "desc": "A reference to a stored file of an image, used to generate a response",
                "type": AbstractDataProviderTypeMap."*string",
                "attr": {
                    "exclusive_with": ("file", "text"),
                },
            },
            */
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelInput") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelInputDataType = new OpenAiModelInputDataType();

public class OpenAiConversationContextDataType inherits HashDataType {
    public {
        const Fields = {
            "previous_response_id": {
                "display_name": "Previous response ID",
                "short_desc": "The previous response ID used to continue a conversation",
                "desc": "The previous response ID used to continue a conversation",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "conversation_id": {
                "display_name": "Conversation ID",
                "short_desc": "Optional conversation identifier",
                "desc": "Optional conversation identifier",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "metadata": {
                "display_name": "Metadata",
                "short_desc": "Set of 16 key-value pairs that can be attached to an object",
                "desc": "Set of 16 key-value pairs that can be attached to an object. This can be useful for "
                    "storing additional information about the object in a structured format. Keys can be a "
                    "maximum of 64 characters long and values can be a maximum of 512 characters long",
                "type": AbstractDataProviderTypeMap."*hash",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiConversationContext") {
        addQoreFields(Fields);
    }
}

public const OpenAiConversationContextDataType = new OpenAiConversationContextDataType();
public const OpenAiConversationContextOrNothingDataType = OpenAiConversationContextDataType.getOrNothingType();

public class ReasoningDataType inherits HashDataType{
    public {
        const Fields = {
            "effort": {
                "display_name": "Effort",
                "short_desc": "Constrains effort on reasoning for reasoning models",
                "desc": "Constrains effort on reasoning for reasoning models. Reducing reasoning effort can result "
                    "in faster responses and fewer tokens used on reasoning in a response.",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Low",
                        "desc": "Low effort",
                        "value": "low",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Medium",
                        "desc": "Medium effort",
                        "value": "medium",
                    },
                    <AllowedValueInfo>{
                        "display_name": "High",
                        "desc": "High effort",
                        "value": "high",
                    },
                ),
                "type": AbstractDataProviderTypeMap."string",
                "default_value": "medium",
            },
            "summary": {
                "display_name": "Summary",
                "short_desc": "A summary of the reasoning performed by the model",
                "desc": "A summary of the reasoning performed by the model. This can be useful for debugging and "
                    "understanding the model's reasoning process",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Auto",
                        "value": "auto",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Concise",
                        "value": "concise",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Detailed",
                        "value": "detailed",
                    },
                ),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() {
        addQoreFields(Fields);
    }
}

public const ReasoningDataType = new ReasoningDataType();
public const ReasoningOrNothingDataType = ReasoningDataType.getOrNothingType();

public class OpenAiModelRepsonseTextFormatDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Format type",
                "short_desc": "The format that the model must output",
                "desc": "The format that the model must output",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Text",
                        "desc": "Free-form text output",
                        "value": "text",
                    },
                    <AllowedValueInfo>{
                        "display_name": "JSON Schema",
                        "desc": "Enables Structured Outputs, which ensures the model will match your supplied JSON "
                            "schema",
                        "value": "json_schema",
                    },
                    <AllowedValueInfo>{
                        "display_name": "JSON object",
                        "desc": "Enables the older JSON mode, which ensures the message the model generates is valid "
                            "JSON. Using `json_schema` is preferred for models that support it",
                        "value": "json_object",
                    },
                ),
                "default_value": "text",
            },
            "json_schema": {
                "display_name": "JSON Schema",
                "short_desc": "JSON schema constraints for structured output",
                "desc": "JSON schema constraints for structured output when type is `json_schema`",
                "type": new HashDataType("ResponseJsonSchema", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "name": {
                            "display_name": "Schema name",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "A descriptive name for the JSON schema",
                        },
                        "schema": {
                            "display_name": "Schema",
                            "type": AbstractDataProviderTypeMap."hash",
                            "desc": "The JSON schema definition for the structured output",
                        },
                        "strict": {
                            "display_name": "Strict?",
                            "type": AbstractDataProviderTypeMap."bool",
                            "desc": "Whether to enforce strict schema adherence",
                            "default_value": True,
                        },
                    }.pairIterator()
                )),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelResponseTextFormat") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelRepsonseTextFormatDataType = new OpenAiModelRepsonseTextFormatDataType();

public class OpenAiModelResponseTextDataType inherits HashDataType {
    public {
        const Fields = {
            "format": {
                "display_name": "Model output format type",
                "short_desc": "The format that the model must output",
                "desc": "The format that the model must output",
                "type": OpenAiModelRepsonseTextFormatDataType,
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelResponseText") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelResponseTextDataType = new OpenAiModelResponseTextDataType();
public const OpenAiModelResponseTextOrNothingDataType = OpenAiModelResponseTextDataType.getOrNothingType();

public class OpenAiModelFileSearchToolComparisonFilterDataType inherits HashDataType {
    public {
        const Fields = {
            "key": {
                "display_name": "Key",
                "short_desc": "The key to compare against the value",
                "desc": "The key to compare against the value",
                "type": AbstractDataProviderTypeMap."string",
            },
            "type": {
                "display_name": "Type",
                "short_desc": "Specifies the comparison operator",
                "desc": "Specifies the comparison operator",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Equals",
                        "value": "eq",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Not equals",
                        "value": "ne",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Greater than",
                        "value": "gt",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Greater than or equals",
                        "value": "gte",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Less than",
                        "value": "lt",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Less than or equals",
                        "value": "lte",
                    },
                ),
            },
            "value": {
                "display_name": "Value",
                "short_desc": "The value to compare against",
                "desc": "The value to compare against; supports `string`, `number`, and `boolean` types",
                "type": AbstractDataProviderTypeMap."auto",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFileSearchToolComparisonFilter") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelFileSearchToolComparisonFilterDataType = new OpenAiModelFileSearchToolComparisonFilterDataType();

public class OpenAiModelFileSearchToolCompoundFilterDataType inherits HashDataType {
    public {
        const Fields = {
            # NOTE the "filters" field requires a reference back to this type
            "filters": {
                "display_name": "Filters",
                "short_desc": "The filters to apply to the search",
                "desc": "The filters to apply to the search",
                "type": AbstractDataProviderTypeMap."softlist",
            },
            "operator": {
                "display_name": "Operator",
                "short_desc": "The operator to use for the compound filter",
                "desc": "The operator to use for the compound filter",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "And",
                        "desc": "And",
                        "value": "and",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Or",
                        "desc": "Or",
                        "value": "or",
                    },
                ),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFileSearchToolCompoundFilter") {
        addQoreFields(Fields);
    }
}

# NOTE: the "filters" field is updated in the module init code to be self-referencing
public const OpenAiModelFileSearchToolCompoundFilterDataType = new OpenAiModelFileSearchToolCompoundFilterDataType();

public class OpenAiModelFileSearchToolFilterDataType inherits HashDataType {
    public {
        const Fields = {
            "comparison": {
                "display_name": "Comparison filter",
                "short_desc": "A comparison filter to apply to the search",
                "desc": "A comparison filter to apply to the search",
                "type": OpenAiModelFileSearchToolComparisonFilterDataType.getOrNothingType(),
                "exclusive_with": ("compound",),
            },
            "compound": {
                "display_name": "Compound filter",
                "short_desc": "A compound filter to apply to the search",
                "desc": "A compound filter to apply to the search",
                "type": OpenAiModelFileSearchToolCompoundFilterDataType.getOrNothingType(),
                "exclusive_with": ("comparison",),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFileSearchToolFilter") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelFileSearchToolFilterDataType = new OpenAiModelFileSearchToolFilterDataType();
public const OpenAiModelFileSearchToolFilterOrNothingDataType =
    OpenAiModelFileSearchToolFilterDataType.getOrNothingType();

public class OpenAiModelFileSearchToolRankingOptionsDataType inherits HashDataType {
    public {
        const Fields = {
            "ranker": {
                "display_name": "Ranker",
                "short_desc": "The ranker to use for the file search",
                "desc": "The ranker to use for the file search",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "score_threshold": {
                "display_name": "Score threshold",
                "short_desc": "The score threshold for the file search, between 0 and 1",
                "desc": "The score threshold for the file search, a number between 0 and 1. Numbers closer to 1 will "
                    "attempt to return only the most relevant results, but may return fewer results",
                "type": AbstractDataProviderTypeMap."*float",
            }
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFileSearchToolRankingOptions") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelFileSearchToolRankingOptionsDataType = new OpenAiModelFileSearchToolRankingOptionsDataType();
public const OpenAiModelFileSearchToolRankingOptionsOrNothingDataType =
    OpenAiModelFileSearchToolRankingOptionsDataType.getOrNothingType();

public class OpenAiModelFileSearchToolDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Type",
                "short_desc": "The type of the file search tool",
                "desc": "The type of the file search tool",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "File search",
                        "desc": "A file search tool",
                        "value": "file_search",
                    },
                ),
                "default_value": "file_search",
            },
            "vector_store_ids": {
                "display_name": "Vector store IDs",
                "short_desc": "The IDs of the vector stores to search",
                "desc": "The IDs of the vector stores to search",
                "type": new ListDataType("VectorStoreIdList", AbstractDataProviderTypeMap."string"),
            },
            "filters": {
                "display_name": "Filters",
                "short_desc": "The filters to apply to the search",
                "desc": "The filters to apply to the search",
                "type": OpenAiModelFileSearchToolFilterOrNothingDataType,
            },
            "max_num_results": {
                "display_name": "Max number of results",
                "short_desc": "The maximum number of results to return from the search",
                "desc": "The maximum number of results to return. This number should be between 1 and 50 inclusive",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "ranking_options": {
                "display_name": "Ranking options",
                "short_desc": "The ranking options to use for the search",
                "desc": "The ranking options to use for the search",
                "type": OpenAiModelFileSearchToolRankingOptionsOrNothingDataType,
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFileSearchTool") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelFileSearchToolDataType = new OpenAiModelFileSearchToolDataType();

public class OpenAiModelFunctionToolDataType inherits HashDataType {
    public {
        const Fields = {
            "name": {
                "display_name": "Function name",
                "short_desc": "The name of the function to call",
                "desc": "The name of the function to call",
                "type": AbstractDataProviderTypeMap."string",
            },
            "parameters": {
                "display_name": "Function parameters",
                "short_desc": "A JSON schema object describing the parameters of the function",
                "desc": "A JSON schema object describing the parameters of the function",
                "type": AbstractDataProviderTypeMap."hash",
            },
            "strict": {
                "display_name": "Strict?",
                "short_desc": "Whether to enforce strict parameter validation",
                "desc": "Whether to enforce strict parameter validation",
                "type": AbstractDataProviderTypeMap."bool",
                "default_value": True,
            },
            "type": {
                "display_name": "Type",
                "short_desc": "The type of the function tool",
                "desc": "The type of the function tool",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Function",
                        "desc": "A function tool",
                        "value": "function",
                    },
                ),
                "default_value": "function",
            },
            "description": {
                "display_name": "Function description",
                "short_desc": "A description of the function used by the model to determine whether or not to call "
                    "it",
                "desc": "A description of the function used by the model to determine whether or not to call it",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelFunctionTool") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelFunctionToolDataType = new OpenAiModelFunctionToolDataType();

public class OpenAiModelUserLocationDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Type",
                "short_desc": "The type of location approximation",
                "desc": "The type of location approximation",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "User location",
                        "value": "approximate",
                    },
                ),
                "default_value": "approximate",
            },
            "city": {
                "display_name": "City",
                "short_desc": "Free text input for the city of the user",
                "desc": "Free text input for the city of the user",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "country": {
                "display_name": "Country",
                "short_desc": "The two-letter ISO country code of the user",
                "desc": "The two-letter ISO country code of the user",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "CZ",
            },
            "region": {
                "display_name": "Region",
                "short_desc": "Free text input for the region of the user",
                "desc": "Free text input for the region of the user",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "Prague",
            },
            "timezone": {
                "display_name": "Timezone",
                "short_desc": "The IANA timezone of the user",
                "desc": "The IANA timezone of the user",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "Europe/Prague",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelUserLocation") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelUserLocationDataType = new OpenAiModelUserLocationDataType();
public const OpenAiModelUserLocationOrNothingDataType = OpenAiModelUserLocationDataType.getOrNothingType();

public class OpenAiModelWebSearchToolDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Type",
                "short_desc": "The type of the web search tool",
                "desc": "The type of the web search tool",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Web search preview",
                        "value": "web_search_preview",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Web search preview 2025-03-11",
                        "value": "web_search_preview_2025_03_11",
                    },
                ),
                "default_value": "web_search_preview_2025_03_11",
            },
            "search_context_size": {
                "display_name": "Search context size",
                "short_desc": "High level guidance for the amount of context window space to use for the search",
                "desc": "High level guidance for the amount of context window space to use for the search",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Low",
                        "value": "low",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Medium",
                        "value": "medium",
                    },
                    <AllowedValueInfo>{
                        "display_name": "High",
                        "value": "high",
                    },
                ),
                "default_value": "medium",
            },
            "user_location": {
                "display_name": "User location",
                "short_desc": "The location of the user making the request",
                "desc": "The location of the user making the request",
                "type": OpenAiModelUserLocationOrNothingDataType,
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelWebSearchTool") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelWebSearchToolDataType = new OpenAiModelWebSearchToolDataType();

public class OpenAiModelComputerUseToolDataType inherits HashDataType {
    public {
        const Fields = {
            "display_height": {
                "display_name": "Display height",
                "short_desc": "The height of the computer display",
                "desc": "The height of the computer display",
                "type": AbstractDataProviderTypeMap."int",
            },
            "display_width": {
                "display_name": "Display width",
                "short_desc": "The width of the computer display",
                "desc": "The width of the computer display",
                "type": AbstractDataProviderTypeMap."int",
            },
            "environment": {
                "display_name": "Environment",
                "short_desc": "The type of computer environment to control",
                "desc": "The type of computer environment to control",
                "type": AbstractDataProviderTypeMap."string",
            },
            "type": {
                "display_name": "Type",
                "short_desc": "The type of the computer use tool",
                "desc": "The type of the computer use tool",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Computer use preview",
                        "value": "computer_use_preview",
                    },
                ),
                "default_value": "computer_use_preview",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelComputerUseTool") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelComputerUseToolDataType = new OpenAiModelComputerUseToolDataType();

public class OpenAiModelToolDataType inherits HashDataType {
    public {
        const Fields = {
            "file_search": {
                "display_name": "File search tool",
                "short_desc": "A tool that searches for relevant content from uploaded files",
                "desc": "A tool that searches for relevant content from uploaded files",
                "type": OpenAiModelFileSearchToolDataType.getOrNothingType(),
                "exclusive_with": ("function", "web_search", "computer_use", "mcp"),
            },
            "function": {
                "display_name": "Function tool",
                "short_desc": "Defines a function in your own code the model can choose to call",
                "desc": "Defines a function in your own code the model can choose to call",
                "type": OpenAiModelFunctionToolDataType.getOrNothingType(),
                "exclusive_with": ("file_search", "web_search", "computer_use", "mcp"),
            },
            "web_search": {
                "display_name": "Web search tool",
                "short_desc": "This tool searches the web for relevant results to use in a response",
                "desc": "This tool searches the web for relevant results to use in a response",
                "type": OpenAiModelWebSearchToolDataType.getOrNothingType(),
                "exclusive_with": ("file_search", "function", "computer_use", "mcp"),
            },
            "computer_use": {
                "display_name": "Computer use tool",
                "short_desc": "A tool that controls a virtual computer",
                "desc": "A tool that controls a virtual computer",
                "type": OpenAiModelComputerUseToolDataType.getOrNothingType(),
                "exclusive_with": ("file_search", "function", "web_search", "mcp"),
            },
            "mcp": {
                "display_name": "MCP tool",
                "short_desc": "Gives the model access to additional tools through the Model Context Protocol",
                "desc": "Gives the model access to additional tools through the Model Context Protocol",
                "type": new HashDataType(AutoHashOrNothingType, "McpTool", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "server_label": {
                            "display_name": "Server label",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "A label for this MCP server, used to identify it in tool calls",
                        },
                        "type": {
                            "display_name": "Type",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The type of the MCP server",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "MCP",
                                    "value": "mcp",
                                },
                            ),
                            "default_value": "mcp",
                        },
                        "allowed_tools": {
                            "display_name": "Allowed tools",
                            "type": AbstractDataProviderTypeMap."any",
                            "desc": "List of allowed tool names or a filter object",
                        },
                        "authorization": {
                            "display_name": "Authorization token",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "The authorization token to use when connecting to the MCP server",
                            "sensitive": True,
                        },
                        "connector_id": {
                            "display_name": "Connector ID",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "Identifier for service connectors, like those available in ChatGPT. One of "
                                "`server_url` or `connector_id` must be provided",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "value": "connector_dropbox",
                                    "display_name": "Dropbox",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_gmail",
                                    "display_name": "Gmail",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_googlecalendar",
                                    "display_name": "Google Calendar",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_googledrive",
                                    "display_name": "Google Drive",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_microsoftteams",
                                    "display_name": "Microsoft Teams",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_outlookcalendar",
                                    "display_name": "Outlook Calendar",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_outlookemail",
                                    "display_name": "Outlook Email",
                                },
                                <AllowedValueInfo>{
                                    "value": "connector_sharepoint",
                                    "display_name": "SharePoint",
                                },
                            ),
                            # allow for future connector ID values
                            "allowed_values_creatable": True,
                            "exclusive_with": ("server_url",),
                            "required_groups": ("server",),
                        },
                        "headers": {
                            "display_name": "Headers",
                            "type": AbstractDataProviderTypeMap."*hash",
                            "desc": "Optional HTTP headers to send to the MCP server. Use for authentication or "
                                "other purposes",
                            "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
                        },
                        "require_approval": {
                            "display_name": "Require approval?",
                            "type": AbstractDataProviderTypeMap."any",
                            "desc": "Specify which of the MCP server's tools require approval",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Always",
                                    "value": "always",
                                    "desc": "All tool calls require approval",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Never",
                                    "value": "never",
                                    "desc": "No tool calls require approval",
                                },
                            ),
                            "default_value": "always",
                            "allowed_values_creatable": True,
                        },
                        "server_description": {
                            "display_name": "Server description",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "Optional description of the MCP server, used to provide more context",
                        },
                        "server_url": {
                            "display_name": "Server URL",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "The URL of the MCP server. One of `server_url` or `connector_id` must be "
                                "provided",
                            "exclusive_with": ("connection_id",),
                            "required_groups": ("server",),
                        },
                    }.pairIterator()
                )),
                "exclusive_with": ("file_search", "function", "web_search", "computer_use"),
            },
            "code_interpreter": {
                "display_name": "Code interpreter tool",
                "short_desc": "A tool that runs Python code to help generate a response to a prompt",
                "desc": "A tool that runs Python code to help generate a response to a prompt",
                "type": new HashDataType(AutoHashOrNothingType, "CodeInterpreterTool", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "container": {
                            "display_name": "Server label",
                            "type": AbstractDataProviderTypeMap."any",
                            "desc": "The code interpreter container. Can be a container ID or an object that "
                                "specifies uploaded file IDs to make available to your code",
                        },
                        "type": {
                            "display_name": "Type",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The type of the code interpreter tool",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Code interpreter",
                                    "value": "code_interpreter",
                                },
                            ),
                            "default_value": "code_interpreter",
                        },
                    }.pairIterator()
                )),
                "exclusive_with": ("file_search", "function", "web_search", "computer_use"),
            },
            "image_generation": {
                "display_name": "Image generation tool",
                "short_desc": "A tool that generates images using a model like 'gpt-image-1'",
                "desc": "A tool that generates images using a model like `gpt-image-1`",
                "type": new HashDataType(AutoHashOrNothingType, "ImageGenerationTool", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "type": {
                            "display_name": "Type",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The type of the image generation tool",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Image generation",
                                    "value": "image_generation",
                                },
                            ),
                            "default_value": "image_generation",
                        },
                        "background": {
                            "display_name": "Background",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "Background type for the generated image",
                            "default_value": "auto",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Auto",
                                    "value": "auto",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Opaque",
                                    "value": "opaque",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Transparent",
                                    "value": "transparent",
                                },
                            ),
                        },
                        "input_fidelity": {
                            "display_name": "Input fidelity",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "Control how much effort the model will exert to match the style and features, "
                                "especially facial features, of input images. This parameter is only supported for "
                                "`gpt-image-1`",
                            "default_value": "low",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "High",
                                    "value": "high",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Low",
                                    "value": "low",
                                },
                            ),
                        },
                        "input_image_mask": {
                            "display_name": "Input image mask",
                            "type": new HashDataType(AutoHashOrNothingType, "ImageGenerationTool", (
                                map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                                    "file_id": {
                                        "display_name": "File ID",
                                        "type": AbstractDataProviderTypeMap."*string",
                                        "desc": "File ID for the mask image",
                                    },
                                    "image_url": {
                                        "display_name": "Image URL",
                                        "type": AbstractDataProviderTypeMap."*string",
                                        "desc": "Base64-encoded mask image",
                                    },
                                }.pairIterator()
                            )),
                            "desc": "Optional mask for inpainting",
                        },
                        "model": {
                            "display_name": "Model",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The image generation model to use",
                            "default_value": "gpt-image-1",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "gpt-image-1",
                                    "value": "gpt-image-1",
                                },
                            ),
                            "allowed_values_creatable": True,
                        },
                        "moderation": {
                            "display_name": "Moderation",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "Moderation level for the generated image",
                            "default_value": "auto",
                        },
                        "output_compression": {
                            "display_name": "Output compression",
                            "type": AbstractDataProviderTypeMap."int",
                            "desc": "Compression level for the generated image",
                            "default_value": 100,
                        },
                        "output_format": {
                            "display_name": "Output format",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The format of the generated image",
                            "default_value": "png",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "PNG",
                                    "value": "png",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "JPG",
                                    "value": "jpg",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "WEBP",
                                    "value": "webp",
                                },
                            ),
                        },
                        "partial_images": {
                            "display_name": "Partial images",
                            "type": AbstractDataProviderTypeMap."int",
                            "desc": "Number of partial images to generate in streaming mode, from `0` (default) to "
                                "`3`",
                            "default_value": 0,
                        },
                        "quality": {
                            "display_name": "Quality",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "Quality level for the generated image",
                            "default_value": "auto",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Auto",
                                    "value": "auto",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Low",
                                    "value": "low",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "Medium",
                                    "value": "medium",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "High",
                                    "value": "high",
                                },
                            ),
                        },
                        "size": {
                            "display_name": "Image size",
                            "short_desc": "The size of the generated image(s)",
                            "desc": "The size of the generated image(s)",
                            "type": AbstractDataProviderTypeMap."string",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Auto",
                                    "value": "auto",
                                    "desc": "The default size for the model (`gpt-image-1` only)",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "1024x1024",
                                    "value": "1024x1024",
                                    "desc": "1024 x 1024 pixels",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "1024x1536",
                                    "value": "1024x1536",
                                    "desc": "1024 x 1536 pixels",
                                },
                                <AllowedValueInfo>{
                                    "display_name": "1536x1024",
                                    "value": "1536x1024",
                                    "desc": "1536 x 1024 pixels",
                                },
                            ),
                            "default_value": "auto",
                        },
                    }.pairIterator()
                )),
                "exclusive_with": ("file_search", "function", "web_search", "computer_use"),
            },
            "local_shell": {
                "display_name": "Local shell tool",
                "short_desc": "A tool that allows the model to execute shell commands in a local environment",
                "desc": "A tool that allows the model to execute shell commands in a local environment",
                "type": new HashDataType(AutoHashOrNothingType, "LocalShellTool", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "type": {
                            "display_name": "Type",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The type of the local shell tool",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Local shell",
                                    "value": "local_shell",
                                },
                            ),
                            "default_value": "local_shell",
                        },
                    }.pairIterator()
                )),
                "exclusive_with": ("file_search", "function", "web_search", "computer_use"),
            },
            "custom_tool": {
                "display_name": "Custom tool",
                "short_desc": "A custom tool defined by the user",
                "desc": "A custom tool defined by the user",
                "type": new HashDataType(AutoHashOrNothingType, "CustomTool", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "name": {
                            "display_name": "Tool name",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The name of the custom tool",
                        },
                        "description": {
                            "display_name": "Tool description",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "A description of the custom tool used by the model to determine whether or not "
                                "to call it",
                        },
                        "type": {
                            "display_name": "Type",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The type of the custom tool",
                            "allowed_values": (
                                <AllowedValueInfo>{
                                    "display_name": "Custom",
                                    "value": "custom",
                                },
                            ),
                            "default_value": "custom",
                        },
                        "format": {
                            "display_name": "Tool parameters",
                            "type": AbstractDataProviderTypeMap."*hash",
                            "desc": "The input format for the custom tool. Default is unconstrained text",
                        },
                    }.pairIterator()
                )),
                "exclusive_with": ("file_search", "function", "web_search", "computer_use"),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() {
        addQoreFields(Fields);
    }
}

public const OpenAiModelToolDataType = new OpenAiModelToolDataType();

public class OpenAiModelCreateResponseRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "input": {
                "display_name": "Input",
                "short_desc": "Text, image, audio, or file inputs to the model, used to generate a response",
                "desc": "Text, image, audio, or file inputs to the model, used to generate a response",
                "type": new SoftListDataType("ModelInputList", OpenAiModelInputDataType),
            },
            "conversation": {
                "display_name": "Conversation",
                "short_desc": "The ID of the server-side conversation that this response belongs to",
                "desc": "The ID of the server-side conversation that this response belongs to.\n\n"
                    "Items from this conversation are prepended to the input items for this request, and the input "
                    "and output items from this response are automatically added to the conversation once the "
                    "response completes.\n\n"
                    "This is the Responses API replacement for Assistants API threads; create conversations with "
                    "the `conversations` data provider.\n\n"
                    "**Note**: cannot be used together with `previous_response_id`",
                "type": AbstractDataProviderTypeMap."*string",
                "example_value": "conv_123",
            },
            "conversation_context": {
                "display_name": "Conversation context",
                "short_desc": "Optional context used to continue a conversation",
                "desc": "Optional context used to continue a conversation. This field is not sent to the OpenAI "
                    "API; it is used to populate `previous_response_id`",
                "type": OpenAiConversationContextOrNothingDataType,
            },
            "conversation_key": {
                "display_name": "Conversation key",
                "short_desc": "Key used for loading and saving conversation context",
                "desc": "Key used for loading and saving conversation context via a configured conversation context "
                    "store. This field is not sent to the OpenAI API",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "instructions": {
                "display_name": "Instructions",
                "short_desc": "Inserts a system (or developer) message as the first item in the model's context",
                "desc": "Inserts a system (or developer) message as the first item in the model's context\n"
                    "When using along with `previous_response_id`, the instructions from a previous response will "
                    "not be carried over to the next response. This makes it simple to swap out system (or "
                    "developer) messages in new responses",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "max_output_tokens": {
                "display_name": "Max output tokens",
                "short_desc": "The maximum number of tokens to generate in the completion",
                "desc": "An upper bound for the number of tokens that can be generated for a response, including "
                    "visible output tokens and reasoning tokens",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "metadata": OpenAiConversationContextDataType::Fields.metadata,
            "parallel_tool_calls": {
                "display_name": "Parallel tool calls?",
                "short_desc": "Whether to allow the model to run tool calls in parallel",
                "desc": "Whether to allow the model to run tool calls in parallel",
                "type": AbstractDataProviderTypeMap."bool",
                "default_value": True,
            },
            "previous_response_id": {
                "display_name": "Previous response ID",
                "short_desc": "The unique ID of the previous response to the model",
                "desc": "The unique ID of the previous response to the model. Use this to create multi-turn "
                    "conversations",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "prompt": {
                "display_name": "Prompt",
                "short_desc": "Configuration options for the prompt sent to the model",
                "desc": "Configuration options for the prompt sent to the model",
                "type": new HashDataType(AutoHashOrNothingType, "Prompt", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "id": {
                            "display_name": "Prompt ID",
                            "type": AbstractDataProviderTypeMap."string",
                            "desc": "The unique identifier of the prompt template to use",
                        },
                        "variables": {
                            "display_name": "Variables",
                            "type": AbstractDataProviderTypeMap."*hash",
                            "desc": "Optional map of values to substitute in for variables in your prompt. The "
                                "substitution values can either be strings, or other Response input types like "
                                "images or files",
                        },
                        "version": {
                            "display_name": "Version",
                            "type": AbstractDataProviderTypeMap."*string",
                            "desc": "Optional version of the prompt template",
                        },
                    }.pairIterator()
                )),
            },
            "prompt_cache_key": {
                "display_name": "Prompt cache key",
                "short_desc": "A key that can be used to cache prompts for the model",
                "desc": "Used by OpenAI to cache responses for similar requests to optimize your cache hit rates",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "reasoning": {
                "display_name": "Reasoning",
                "short_desc": "Configuration options for o-series reasoning models",
                "desc": "Configuration options for o-series reasoning models",
                "type": ReasoningOrNothingDataType,
            },
            "safety_identifier": {
                "display_name": "Safety identifier",
                "short_desc": "An optional unique identifier that enables additional safety checks",
                "desc": "A stable identifier used to help detect users of your application that may be violating "
                    "OpenAI's usage policies. The IDs should be a string that uniquely identifies each user. OpenAI "
                    "recommends hashing their username or email address, in order to avoid sending any identifying "
                    "information",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "service_tier": {
                "display_name": "Service tier",
                "short_desc": "Specifies the latency tier to use for processing the request",
                "desc": "Specifies the latency tier to use for processing the request",
                "type": AbstractDataProviderTypeMap."string",
                "default_value": "auto",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Auto",
                        "desc": "If the Project is Scale tier enabled, the system will utilize scale tier credits "
                            "until they are exhausted; if not, the request will be processed using the default "
                            "service tier with a lower uptime SLA and no latency guarentee",
                        "value": "auto",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Default",
                        "desc": "The request will be processed using the default service tier with a lower uptime "
                            "SLA and no latency guarentee",
                        "value": "default",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Flex",
                        "desc": "The request will be processed using the flex service tier",
                        "value": "flex",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Priority",
                        "desc": "The request will be processed using the priority service tier",
                        "value": "priority",
                    },
                ),
            },
            "store": {
                "display_name": "Store?",
                "short_desc": "Whether to store the generated model response for later retrieval via API",
                "desc": "Whether to store the generated model response for later retrieval via API",
                "type": AbstractDataProviderTypeMap."bool",
                "default_value": False,
            },
            "stream": OpenAiChatCompletionRequestType::Fields.stream,
            "stream_options": {
                "display_name": "Stream options",
                "short_desc": "Options for controlling the stream output",
                "desc": "Options for controlling the stream output",
                "type": new HashDataType(AutoHashOrNothingType, "StreamOptions", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "include_obfuscation": {
                            "display_name": "Include obfuscation?",
                            "type": AbstractDataProviderTypeMap."bool",
                            "desc": "When true, stream obfuscation will be enabled. Stream obfuscation adds random "
                                "characters to an `obfuscation` field on streaming delta events to normalize payload "
                                "sizes as a mitigation to certain side-channel attacks. These obfuscation fields are "
                                "included by default, but add a small amount of overhead to the data stream. You can "
                                "set `include_obfuscation` to `false` to optimize for bandwidth if you trust the "
                                "network links between your application and the OpenAI API",
                        },
                    }.pairIterator()
                )),
            },
            "temperature": OpenAiChatCompletionRequestType::Fields.temperature,
            "text": {
                "display_name": "Response text format",
                "short_desc": "Configuration options for a text response from the model",
                "desc": "Configuration options for a text response from the model",
                "type": OpenAiModelResponseTextOrNothingDataType,
            },
            "tool_choice": OpenAiChatCompletionRequestType::Fields.tool_choice,
            "tools": {
                "display_name": "Tools",
                "short_desc": "The tools that the model can use to generate a response",
                "desc": "The tools that the model can use to generate a response",
                "type": new SoftListDataType("*ModelToolList", OpenAiModelToolDataType, True),
            },
            "top_logprobs": {
                "display_name": "Top log probabilities",
                "short_desc": "The number of most likely tokens to return at each token position",
                "desc": "An integer between `0` and `20` specifying the number of most likely tokens to return at "
                    "each token position, each with an associated log probability",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "top_p": OpenAiChatCompletionRequestType::Fields.top_p,
            "truncation": {
                "display_name": "Truncation",
                "short_desc": "The truncation strategy to use for the model response",
                "desc": "The truncation strategy to use for the model response",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Auto",
                        "desc": " the context of this response and previous ones exceeds the model's context window "
                            "size, the model will truncate the response to fit the context window by dropping input "
                            "items in the middle of the conversation",
                        "value": "auto",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Disabled",
                        "desc": "If a model response will exceed the context window size for a model, the request "
                            "will fail with a 400 error",
                        "value": "disabled",
                    },
                ),
                "default_value": "disabled",
            },
            "user": {
                "display_name": "User",
                "short_desc": "An identifier for your end user, used for abuse detection",
                "desc": "A unique identifier representing your end-user, which can help OpenAI to monitor and detect "
                    "abuse",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelCreateResponseRequest") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelCreateResponseRequestDataType = new OpenAiModelCreateResponseRequestDataType();

public class OpenAiModelCreateErrorDataType inherits HashDataType {
    public {
        const Fields = {
            "code": {
                "display_name": "Error code",
                "short_desc": "The error code for the response",
                "desc": "The error code for the response",
                "type": AbstractDataProviderTypeMap."string",
            },
            "message": {
                "display_name": "Error message",
                "short_desc": "A human-readable description of the error",
                "desc": "A human-readable description of the error",
                "type": AbstractDataProviderTypeMap."string",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelCreateError") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelCreateErrorDataType = new OpenAiModelCreateErrorDataType();
public const OpenAiModelCreateErrorOrNothingDataType = OpenAiModelCreateErrorDataType.getOrNothingType();

public class OpenAiModelCreateIncompleteDetailsDataType inherits HashDataType {
    public {
        const Fields = {
            "reason": {
                "display_name": "Reason",
                "short_desc": "The reason the response is incomplete",
                "desc": "The reason the response is incomplete",
                "type": AbstractDataProviderTypeMap."string",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelCreateIncompleteDetails") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelCreateIncompleteDetailsDataType = new OpenAiModelCreateIncompleteDetailsDataType();
public const OpenAiModelCreateIncompleteDetailsOrNothingDataType =
    OpenAiModelCreateIncompleteDetailsDataType.getOrNothingType();

public class OpenAiModelUsageInputTokensDetailsDataType inherits HashDataType {
    public {
        const Fields = {
            "cached_tokens": {
                "display_name": "Cached tokens",
                "short_desc": "The number of tokens that were retrieved from the cache",
                "desc": "The number of tokens that were retrieved from the cache",
                "type": AbstractDataProviderTypeMap."int",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelUsageInputTokensDetails") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelUsageInputTokensDetailsDataType = new OpenAiModelUsageInputTokensDetailsDataType();

public class OpenAiModelUsageOutputTokensDetailsDataType inherits HashDataType {
    public {
        const Fields = {
            "reasoning_tokens": {
                "display_name": "Reasoning tokens",
                "short_desc": "The number of reasoning tokens",
                "desc": "The number of reasoning tokens",
                "type": AbstractDataProviderTypeMap."int",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelUsageOutputTokensDetails") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelUsageOutputTokensDetailsDataType = new OpenAiModelUsageOutputTokensDetailsDataType();

public class OpenAiModelUsageDataType inherits HashDataType {
    public {
        const Fields = {
            "input_tokens": {
                "display_name": "Input tokens",
                "short_desc": "The number of tokens in the input",
                "desc": "The number of tokens in the input",
                "type": AbstractDataProviderTypeMap."int",
            },
            "input_tokens_details": {
                "display_name": "Input tokens details",
                "short_desc": "Details about the input tokens used in the request",
                "desc": "Details about the input tokens used in the request",
                "type": OpenAiModelUsageInputTokensDetailsDataType,
            },
            "output_tokens": {
                "display_name": "Output tokens",
                "short_desc": "The number of tokens in the output",
                "desc": "The number of tokens in the output",
                "type": AbstractDataProviderTypeMap."int",
            },
            "output_tokens_details": {
                "display_name": "Output tokens details",
                "short_desc": "Details about the output tokens used in the request",
                "desc": "Details about the output tokens used in the request",
                "type": OpenAiModelUsageOutputTokensDetailsDataType,
            },
            "total_tokens": {
                "display_name": "Total tokens",
                "short_desc": "The total number of tokens used in the request and response",
                "desc": "The total number of tokens used in the request and response",
                "type": AbstractDataProviderTypeMap."int",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType(AutoHashOrNothingType, "OpenAiModelUsage") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelUsageDataType = new OpenAiModelUsageDataType();

public class OpenAiResponseOutputContentDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Content type",
                "short_desc": "The output content type",
                "desc": "The output content type",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Output text",
                        "value": "output_text",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Output image",
                        "value": "output_image",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Output audio",
                        "value": "output_audio",
                    },
                ),
                "allowed_values_creatable": True,
            },
            "text": {
                "display_name": "Text",
                "short_desc": "Text output from the model",
                "desc": "Text output from the model",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "image_url": {
                "display_name": "Image URL",
                "short_desc": "URL to the generated image output",
                "desc": "URL to the generated image output",
                "type": AbstractDataProviderTypeMap."*uri",
            },
            "audio": {
                "display_name": "Audio data",
                "short_desc": "Base64-encoded audio output",
                "desc": "Base64-encoded audio output",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "format": {
                "display_name": "Audio format",
                "short_desc": "Audio format for output audio",
                "desc": "Audio format for output audio",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "file_id": {
                "display_name": "File ID",
                "short_desc": "File ID for output content",
                "desc": "File ID for output content",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "annotations": {
                "display_name": "Annotations",
                "short_desc": "Annotations for output text",
                "desc": "Annotations for output text",
                "type": new ListDataType("*OutputAnnotations", AbstractDataProviderTypeMap."hash", True),
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiResponseOutputContent") {
        addQoreFields(Fields);
        setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
    }
}

public const OpenAiResponseOutputContentDataType = new OpenAiResponseOutputContentDataType();

public class OpenAiResponseOutputItemDataType inherits HashDataType {
    public {
        const Fields = {
            "type": {
                "display_name": "Output type",
                "short_desc": "The type of output item",
                "desc": "The type of output item",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Message",
                        "value": "message",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Tool call",
                        "value": "tool_call",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Tool result",
                        "value": "tool_result",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Output text",
                        "value": "output_text",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Output image",
                        "value": "output_image",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Output audio",
                        "value": "output_audio",
                    },
                ),
                "allowed_values_creatable": True,
            },
            "id": {
                "display_name": "ID",
                "short_desc": "Output item ID",
                "desc": "Output item ID",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "status": {
                "display_name": "Status",
                "short_desc": "Output item status",
                "desc": "Output item status",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "role": {
                "display_name": "Role",
                "short_desc": "Role for message outputs",
                "desc": "Role for message outputs",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "content": {
                "display_name": "Content",
                "short_desc": "Output content parts",
                "desc": "Output content parts",
                "type": new ListDataType("*ResponseOutputContent", OpenAiResponseOutputContentDataType, True),
            },
            "name": {
                "display_name": "Tool name",
                "short_desc": "Tool name for tool call outputs",
                "desc": "Tool name for tool call outputs",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "arguments": {
                "display_name": "Tool arguments",
                "short_desc": "Tool call arguments",
                "desc": "Tool call arguments",
                "type": AbstractDataProviderTypeMap."any",
            },
            "call_id": {
                "display_name": "Call ID",
                "short_desc": "Tool call ID",
                "desc": "Tool call ID",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "tool_call_id": {
                "display_name": "Tool call ID",
                "short_desc": "Tool call ID",
                "desc": "Tool call ID",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "output": {
                "display_name": "Tool output",
                "short_desc": "Output from a tool call",
                "desc": "Output from a tool call",
                "type": AbstractDataProviderTypeMap."any",
            },
            "error": {
                "display_name": "Error",
                "short_desc": "Error output details",
                "desc": "Error output details",
                "type": AbstractDataProviderTypeMap."*hash",
            },
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiResponseOutputItem") {
        addQoreFields(Fields);
        setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
    }
}

public const OpenAiResponseOutputItemDataType = new OpenAiResponseOutputItemDataType();

public class OpenAiModelCreateResponseResponseDataType inherits HashDataType {
    public {
        const Fields = {
            "conversation": {
                "display_name": "Conversation",
                "short_desc": "The server-side conversation that this response belonged to",
                "desc": "The server-side conversation that this response belonged to; the input and output items "
                    "from this response were automatically added to this conversation",
                "type": new HashDataType(AutoHashOrNothingType, "ResponseConversation", (
                    map {$1.key: new QoreDataField({"name": $1.key} + $1.value)}, {
                        "id": {
                            "display_name": "Conversation ID",
                            "short_desc": "The unique ID of the conversation",
                            "desc": "The unique ID of the conversation that this response was associated with",
                            "type": AbstractDataProviderTypeMap."string",
                            "example_value": "conv_123",
                        },
                    }.pairIterator()
                )),
            },
            "conversation_context": {
                "display_name": "Conversation context",
                "short_desc": "Conversation context for persisting state across requests",
                "desc": "Conversation context for persisting state across requests",
                "type": OpenAiConversationContextOrNothingDataType,
            },
            "created_at": {
                "display_name": "Created at",
                "short_desc": "The date and time the model response was created",
                "desc": "The date and time the model response was created",
                "type": AbstractDataProviderTypeMap.epoch,
            },
            "error": {
                "display_name": "Error",
                "short_desc": "An error object returned when the model fails to generate a Response",
                "desc": "An error object returned when the model fails to generate a Response",
                "type": OpenAiModelCreateErrorOrNothingDataType,
            },
            "id": {
                "display_name": "Response ID",
                "short_desc": "The unique ID of the model response",
                "desc": "The unique ID of the model response",
                "type": AbstractDataProviderTypeMap."string",
            },
            "incomplete_details": {
                "display_name": "Incomplete details",
                "short_desc": "Details about why the response is incomplete",
                "desc": "Details about why the response is incomplete",
                "type": OpenAiModelCreateIncompleteDetailsOrNothingDataType,
            },
            "instructions": {
                "display_name": "Instructions",
                "short_desc": "The instructions used to generate the model response",
                "desc": "The instructions used to generate the model response",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "max_output_tokens": {
                "display_name": "Max output tokens",
                "short_desc": "The maximum number of tokens that can be generated for the response",
                "desc": "An upper bound for the number of tokens that can be generated for a response, including "
                    "visible output tokens and reasoning tokens",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "metadata": OpenAiConversationContextDataType::Fields.metadata,
            "model": {
                "display_name": "Model",
                "short_desc": "The model used to generate the response",
                "desc": "The model used to generate the response",
                "type": AbstractDataProviderTypeMap."string",
            },
            "object": {
                "display_name": "Object type",
                "short_desc": "The type of object returned by the model",
                "desc": "The type of object returned by the model",
                "type": AbstractDataProviderTypeMap."string",
                "default_value": "response",
            },
            "output": {
                "display_name": "Output",
                "short_desc": "An array of content items generated by the model",
                "desc": "An array of content items generated by the model",
                "type": new ListDataType("*ModelOutputList", OpenAiResponseOutputItemDataType, True),
            },
            "output_text": {
                "display_name": "Output text",
                "short_desc": "The text generated by the model",
                "desc": "SDK-only convenience property that contains the aggregated text output from all "
                    "`output_text` items in the output array, if any",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "tool_calls": {
                "display_name": "Tool calls",
                "short_desc": "Tool call output items",
                "desc": "SDK-only convenience property with output items of type `tool_call`",
                "type": new ListDataType("*ModelOutputToolCalls", OpenAiResponseOutputItemDataType, True),
            },
            "tool_results": {
                "display_name": "Tool results",
                "short_desc": "Tool result output items",
                "desc": "SDK-only convenience property with output items of type `tool_result`",
                "type": new ListDataType("*ModelOutputToolResults", OpenAiResponseOutputItemDataType, True),
            },
            "parallel_tool_calls": {
                "display_name": "Parallel tool calls?",
                "short_desc": "Whether the model was allowed to run tool calls in parallel",
                "desc": "Whether the model was allowed to run tool calls in parallel",
                "type": AbstractDataProviderTypeMap."bool",
            },
            "previous_response_id": {
                "display_name": "Previous response ID",
                "short_desc": "The unique ID of the previous response to the model",
                "desc": "The unique ID of the previous response to the model. Use this to create multi-turn "
                    "conversations",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "reasoning": OpenAiModelCreateResponseRequestDataType::Fields.reasoning,
            "service_tier": OpenAiModelCreateResponseRequestDataType::Fields.service_tier,
            "status": {
                "display_name": "Status",
                "short_desc": "The status of the model response",
                "desc": "The status of the model response",
                "type": AbstractDataProviderTypeMap."string",
                "allowed_values": (
                    <AllowedValueInfo>{"display_name": "Cancelled", "value": "cancelled"},
                    <AllowedValueInfo>{"display_name": "Queued", "value": "queued"},
                    <AllowedValueInfo>{
                        "display_name": "Completed",
                        "value": "completed",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Incomplete",
                        "value": "incomplete",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Failed",
                        "value": "failed",
                    },
                    <AllowedValueInfo>{
                        "display_name": "In progress",
                        "value": "in_progress",
                    },
                ),
            },
            "temperature": OpenAiModelCreateResponseRequestDataType::Fields.temperature,
            "text": OpenAiModelCreateResponseRequestDataType::Fields.text,
            "tool_choice": OpenAiModelCreateResponseRequestDataType::Fields.tool_choice,
            "tools": OpenAiModelCreateResponseRequestDataType::Fields.tools,
            "top_p": OpenAiModelCreateResponseRequestDataType::Fields.top_p,
            "truncation": OpenAiModelCreateResponseRequestDataType::Fields.truncation,
            "usage": {
                "display_name": "Usage",
                "short_desc": "The usage information for the model response",
                "desc": "Represents token usage details including input tokens, output tokens, a breakdown of output "
                    "tokens, and the total tokens used.",
                "type": OpenAiModelUsageDataType,
            },
            "user": OpenAiModelCreateResponseRequestDataType::Fields.user,
        };
    }

    #! Creates the object from the arguments
    constructor() : HashDataType("OpenAiModelCreateResponseResponse") {
        addQoreFields(Fields);
    }
}

public const OpenAiModelCreateResponseResponseDataType = new OpenAiModelCreateResponseResponseDataType();
}
