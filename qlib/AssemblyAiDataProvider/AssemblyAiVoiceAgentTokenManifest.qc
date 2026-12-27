# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AssemblyAiDataProvider API action manifest

/** AssemblyAiVoiceAgentTokenManifest.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Curated actions and resource selections for the voice-agent-token API
public class AssemblyAiVoiceAgentTokenManifest {
    public {
        #! Resource listings used by action dropdowns
        const hash<string, hash<RestSchemaReferenceDataInfo>> ReferenceData = {

        };

        #! Stable action contracts resolved against the vendored API description
        const list<hash<RestSchemaActionInfo>> Manifest = (
            <RestSchemaActionInfo>{
                "action": "create-voice-agent-token",
                "method": "POST",
                "path": "/v1/token",
                "operation_id": "generateVoiceAgentToken",
                "display_name": "Create voice agent token",
                "short_desc": "Issue a temporary credential for a voice agent session",
                "desc": "Create a temporary token for Voice Agent WebSocket sessions. The token can open several sessions until its redemption window ends, so keep the window short. Usage is attributed to the project that owns this connection.",
                "groups": ("Voice Agents",),
                "fields": {
                    "product": <RestSchemaFieldOverlayInfo>{"display_name": "Product", "short_desc": "The product that the token is for",
                        "desc": "The product that the token is for; this action creates tokens for voice agents only.",
                        "default_value": "speech_to_speech", "allowed_values": (<AllowedValueInfo>{"value": "speech_to_speech", "display_name": "Voice agents"},)},
                },
            },
        );
    }
}
}
