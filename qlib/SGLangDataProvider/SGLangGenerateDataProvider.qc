# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SGLangDataProvider module definition

/** SGLangGenerateDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SGLangDataProvider module
public namespace SGLangDataProvider {
#! Data provider for SGLang's native <tt>/generate</tt> endpoint with constrained decoding
/** Calls the <tt>POST /generate</tt> endpoint (not <tt>/v1/*</tt>).  This is SGLang's native
    interface and the one that enables constrained decoding: the model is
    guaranteed to emit output matching a JSON schema, regex, or EBNF grammar.

    The provider accepts flattened convenience fields (<tt>temperature</tt>, <tt>max_new_tokens</tt>,
    <tt>json_schema</tt>, <tt>regex</tt>, <tt>ebnf</tt>) and merges them into the <tt>sampling_params</tt> hash
    before dispatching, so callers can set them at the top level in action forms
    without having to build the nested structure manually.
*/
public class SGLangGenerateDataProvider inherits SGLangDataProviderCommon {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "generate",
            "type": "SGLangGenerateDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Request type
        static SGLangGenerateRequestDataType RequestType = new SGLangGenerateRequestDataType();

        #! Response type
        static SGLangGenerateResponseDataType ResponseType = new SGLangGenerateResponseDataType();

        #! Flattened sampling parameter keys merged into <tt>sampling_params</tt>
        const FlatSamplingKeys = ("temperature", "max_new_tokens", "json_schema", "regex", "ebnf");
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest) : SGLangDataProviderCommon(rest) {
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : SGLangDataProviderCommon(options) {
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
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

    #! Makes a request and returns the response
    /** A single prompt is answered with a hash with the text.  When the server gives several answers (for a list of
        prompts, or when \c n in \c sampling_params is more than 1), \c results has a list of such hashes.

        Merges any flattened sampling-parameter convenience fields into <tt>sampling_params</tt>
        before dispatching.  The <tt>/generate</tt> endpoint does not take a <tt>model</tt> field —
        the server serves exactly one model, so there is nothing to override per-request.

        @throw SGLANG-REQUEST-ERROR not exactly one of \c text and \c input_ids is given
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        if (req.typeCode() == NT_HASH) {
            if (req.text.val() == req.input_ids.val()) {
                throw "SGLANG-REQUEST-ERROR", sprintf("exactly one of \"text\" and \"input_ids\" is required; got %s",
                    req.text.val() ? "both" : "neither");
            }
            # the server answers a request that also has the other field with an empty list with no result
            remove req{req.text.val() ? "input_ids" : "text"};
            # the server answers a list of prompts with a list, also if it has one prompt only; the type of the field makes
            # a list of a single prompt
            if (req.text.typeCode() == NT_LIST && req.text.size() == 1) {
                req.text = req.text[0];
            }
            # "auto!": the caller's hash may be narrowed, ex: to hash<string, int> for {"n": 2}, which takes no float
            hash<auto!> sampling = req.sampling_params.typeCode() == NT_HASH ? req.sampling_params : {};
            foreach string k in (FlatSamplingKeys) {
                # a temperature of 0 is a value (greedy decoding); an empty string is a constraint left empty
                if (exists req{k} && req{k} !== "") {
                    sampling{k} = req{k};
                    remove req{k};
                }
            }
            if (sampling) {
                req.sampling_params = sampling;
            }
        }
        auto body = doNativeCommand("POST", SGLangRestClient::SGLangRestClientBase::GenerateEndpoint, req).body;
        return body.typeCode() == NT_LIST ? {"results": body} : body;
    }
}
}
