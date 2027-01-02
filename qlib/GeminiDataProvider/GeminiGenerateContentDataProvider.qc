# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GeminiDataProvider module definition

/* GeminiGenerateContentDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GeminiDataProvider module
public namespace GeminiDataProvider {
#! The Gemini generate content data provider (multi-turn chat)
public class GeminiGenerateContentDataProvider inherits GeminiDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "generate-content",
            "type": "GeminiGenerateContentDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        const RequestType = new GeminiGenerateContentRequestDataType();

        #! Response type
        const ResponseType = new GeminiGenerateContentResponseDataType();
    }

    #! Creates the object from the REST client
    constructor(RestClientIo::RestClientIo rest) : GeminiDataProviderBase(rest) {
    }

    #! Creates the object from constructor options
    constructor(hash<auto> options) : GeminiDataProviderBase(options) {
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string model = geminiResourceId("models", remove req.model);
        # Handle prompt shortcut: wrap into contents structure
        if (req.prompt) {
            string prompt = remove req.prompt;
            req.contents = ({
                "role": "user",
                "parts": ({"text": prompt},),
            },);
        } else if (!req.contents) {
            throw "GENERATE-CONTENT-ERROR", "either 'prompt' or 'contents' must be provided";
        }
        # Auto-fill missing role on content items (default to "user")
        req.contents = map $1 + ($1.role ? {} : {"role": "user"}), req.contents;
        # Wrap systemInstruction string into Content format
        if (req.systemInstruction.typeCode() == NT_STRING) {
            req.systemInstruction = {"parts": ({"text": req.systemInstruction},)};
        } else if (req.systemInstruction) {
            delete req.systemInstruction.role;
        }
        # Map fileSearchStore to tools structure
        if (req.fileSearchStore) {
            string store = remove req.fileSearchStore;
            if (store !~ /^fileSearchStores\//) {
                store = "fileSearchStores/" + store;
            }
            req.tools = ({"file_search": {"file_search_store_names": (store,)}},);
        }
        string path = buildModelPath(model, "generateContent");
        return doRestCommand("POST", path, GeminiBodyShape::normalizeGenerationConfig(model, req)).body;
    }

    #! Returns the description of a successful request message, if any
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the description of a response message, if this object represents a response message
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
