# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore StabilityAiDataProvider data type definitions

/** StabilityAiDataTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace StabilityAiDataProvider {
public class StabilityAiGenerateImageRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "prompt": {
                "display_name": "Prompt",
                "short_desc": "Text prompt describing the image",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Text prompt describing the desired image.  Be specific "
                    "about subject, style, lighting, and composition for best "
                    "results.",
                "required": True,
                "example_value": "a serene mountain landscape at sunrise, "
                    "painted in the style of Caspar David Friedrich",
            },
            "model": {
                "display_name": "Model",
                "short_desc": "Stability AI model identifier",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Stability AI model identifier — `ultra` for highest "
                    "quality, `sd3` for a concrete SD3.5 model, "
                    "or `core` for the faster / cheaper model.",
                "default_value": "ultra",
                "has_dependents": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "ultra", "display_name": "Ultra (highest quality)"},
                    <AllowedValueInfo>{"value": "sd3",   "display_name": "Stable Diffusion 3 / 3.5"},
                    <AllowedValueInfo>{"value": "core",  "display_name": "Core (faster, cheaper)"},
                ),
            },
            "output_format": {
                "display_name": "Output format",
                "short_desc": "Output image format",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Output image format.",
                "default_value": "png",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "png",  "display_name": "PNG"},
                    <AllowedValueInfo>{"value": "jpeg", "display_name": "JPEG"},
                    <AllowedValueInfo>{"value": "webp", "display_name": "WebP"},
                ),
            },
            "aspect_ratio": {
                "display_name": "Aspect ratio",
                "short_desc": "Output aspect ratio",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Output aspect ratio.  Common values: `1:1` (square), "
                    "`16:9` (landscape video), `9:16` (portrait video), `5:4`, "
                    "`4:5`, `21:9` (cinemascope).",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "1:1",   "display_name": "1:1 (square)"},
                    <AllowedValueInfo>{"value": "16:9",  "display_name": "16:9 (landscape video)"},
                    <AllowedValueInfo>{"value": "9:16",  "display_name": "9:16 (portrait video)"},
                    <AllowedValueInfo>{"value": "5:4",   "display_name": "5:4 (standard)"},
                    <AllowedValueInfo>{"value": "4:5",   "display_name": "4:5 (portrait)"},
                    <AllowedValueInfo>{"value": "21:9",  "display_name": "21:9 (Cinemascope)"},
                    <AllowedValueInfo>{"value": "9:21",  "display_name": "9:21 (tall Cinemascope)"},
                    <AllowedValueInfo>{"value": "2:3",   "display_name": "2:3 (tall portrait)"},
                    <AllowedValueInfo>{"value": "3:2",   "display_name": "3:2 (wide landscape)"},
                ),
            },
            "negative_prompt": {
                "display_name": "Negative prompt",
                "short_desc": "What you don't want in the image",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Text describing what to avoid in the image — e.g. "
                    "`blurry, low quality, text, watermark`.",
                "example_value": "blurry, low quality, watermark",
            },
            "seed": {
                "display_name": "Seed",
                "short_desc": "Random seed for reproducibility (0–4294967294)",
                "type": AbstractDataProviderTypeMap."*softint",
                "desc": "Random seed used for generation — passing the same "
                    "seed + prompt should produce the same image.  `0` (default) "
                    "uses a random seed.",
            },
            "style_preset": {
                "display_name": "Style preset",
                "short_desc": "Visual style preset for the generated image",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Apply a documented style preset with Core, Ultra, or SD3.5.",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "enhance", "display_name": "Enhanced"},
                    <AllowedValueInfo>{"value": "photographic",       "display_name": "Photographic"},
                    <AllowedValueInfo>{"value": "cinematic",          "display_name": "Cinematic"},
                    <AllowedValueInfo>{"value": "digital-art",        "display_name": "Digital art"},
                    <AllowedValueInfo>{"value": "anime",              "display_name": "Anime"},
                    <AllowedValueInfo>{"value": "comic-book",         "display_name": "Comic book"},
                    <AllowedValueInfo>{"value": "fantasy-art",        "display_name": "Fantasy art"},
                    <AllowedValueInfo>{"value": "line-art",           "display_name": "Line art"},
                    <AllowedValueInfo>{"value": "analog-film",        "display_name": "Analog film"},
                    <AllowedValueInfo>{"value": "neon-punk",          "display_name": "Neon punk"},
                    <AllowedValueInfo>{"value": "isometric",          "display_name": "Isometric"},
                    <AllowedValueInfo>{"value": "low-poly",           "display_name": "Low poly"},
                    <AllowedValueInfo>{"value": "origami",            "display_name": "Origami"},
                    <AllowedValueInfo>{"value": "modeling-compound",  "display_name": "Modeling compound"},
                    <AllowedValueInfo>{"value": "3d-model",           "display_name": "3D model"},
                    <AllowedValueInfo>{"value": "pixel-art",          "display_name": "Pixel art"},
                    <AllowedValueInfo>{"value": "tile-texture",       "display_name": "Tile texture"},
                ),
            },
        };
    }
    constructor() {
        addQoreFields(Fields);
        auto fields = StabilityAiApi::getActionSet().getOperationEx("generate-sd3").getRequestFields();
        foreach string name in ("mode", "cfg_scale") {
            addField(fields{name}.getRenamedField(name).setAttributes({"depends_on": ("model=sd3",)}));
        }
        addField(fields.representation);
        addField(fields.model.getRenamedField("sd3_model", "SD3.5 model")
            .setAttributes({"depends_on": ("model=sd3",)}));
        # Ultra accepts an initial image without SD3's mode selector. Copy fields before changing attributes,
        # so the separately published Ultra and SD3 action forms remain immutable.
        auto ultra = StabilityAiApi::getActionSet().getOperationEx("generate-ultra").getRequestFields();
        addField(ultra.image.getRenamedField("image").setAttributes({"depends_on": ("model",)}));
        addField(ultra.strength.getRenamedField("strength").setAttributes({"depends_on": ("image",)}));
    }
}

public class StabilityAiGenerateImageResponseDataType inherits HashDataType {
    private {
        const Fields = {
            "image": {
                "display_name": "Image bytes",
                "desc": "Raw image bytes in the requested format.",
                "type": AbstractDataProviderTypeMap."binary",
            },
            "content_type": {
                "display_name": "Content type",
                "desc": "MIME type of the image (e.g. `image/png`, "
                    "`image/jpeg`, `image/webp`).",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "finish_reason": {
                "display_name": "Finish reason",
                "desc": "Stability AI finish reason — typically `SUCCESS` or "
                    "`CONTENT_FILTERED` when the safety filter blocked the request.",
                "type": AbstractDataProviderTypeMap."*string",
            },
            "seed": {
                "display_name": "Seed",
                "desc": "The seed Stability AI used for this generation.",
                "type": AbstractDataProviderTypeMap."*string",
            },
        };
    }
    constructor() { addQoreFields(Fields); }
}
}
