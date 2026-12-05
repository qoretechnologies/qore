"""English data-provider captions use sentence case (#6784)."""
from functools import lru_cache
import base64
import json
from pathlib import Path
import re
import unittest


HERE = Path(__file__).resolve().parent
QLIB = HERE.parents[2] / "qlib"
WORD = re.compile(r"\w+")
PROPER = json.loads((HERE / "provider-label-proper-names.json").read_text())
# These labels are also shown for saved choices and are covered by FieldCaptionIdentities.qtest.
SAVED_CHOICES = {
    ("AnthropicDataProvider", "Max Tokens"): "max_tokens",
    ("ConvertApiDataProvider", "File Name"): "filename",
    ("AzureOpenAiDataProvider", "API Key"): "api_key",
    ("AzureOpenAiRestClient", "API Key"): "api_key",
    ("PineconeDataProvider", "API Key"): "api_key",
}
STRING = r'''(?:"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')'''
SOURCE = re.compile(
    r'''(?P<key>"display_name"|'display_name')\s*:\s*|'''
    r'''(?P<renamed>\.getRenamedField\(\s*"[^"\\]*"\s*,\s*)|'''
    r'''(?P<const>\b(?:const\s+(?:string\s+)?DisplayName\s*=|string\s+getDisplayName\(\)\s*\{\s*return)\s*)|'''
    r'''(?P<skip>/\*.*?\*/|\#[^\n]*|''' + STRING + r''')''', re.DOTALL)
VALUE = re.compile(STRING)
LITERAL_SEPARATOR = re.compile(r"\s*(?:\+\s*)?")
BOUNDARY = re.compile(r'''\s*[,};)]''')


def sources(text):
    """Yield the spans of complete literal captions, skipping examples in comments or strings."""
    for match in SOURCE.finditer(text):
        if match.lastgroup == "skip":
            continue
        value = VALUE.match(text, match.end())
        if value is None:
            continue
        start = value.start()
        parts = []
        while value:
            parts.append(value[0][1:-1])
            end = value.end()
            if BOUNDARY.match(text, end):
                yield start + 1, end - 1, "".join(parts)
                break
            # Qore allows adjacent literals as well as an explicit plus.
            end = LITERAL_SEPARATOR.match(text, end).end()
            value = VALUE.match(text, end)


def saved_choice(owner, label, text, start):
    identity = SAVED_CHOICES.get((owner, label))
    if identity is None:
        return False
    # Match the containing choice record; field and option captions with these names do change.
    record = text[text.rfind("{", 0, start) + 1:text.find("}", start)]
    return bool(re.search(rf"""["']value["']\s*:\s*["']{identity}["']""", record))


def saved_catalog_choice(owner, key, label):
    identity = SAVED_CHOICES.get((owner, label))
    if identity is None:
        return False
    encoded = base64.urlsafe_b64encode(f"string:{identity}".encode()).decode().rstrip("=")
    return key.endswith(f".allowed-value.{encoded}.display_name")


def catalogs():
    for path in QLIB.glob("**/data-provider.*/root.json"):
        yield path, json.loads(path.read_text())["locales"]["root"]["messages"]


def owner_of(path):
    return path.relative_to(QLIB).parts[0].removesuffix(".qm").removesuffix(".i18n")


def app_names():
    result = {}
    for path, messages in catalogs():
        for key, entry in messages.items():
            if re.fullmatch(r"app\.[^.]+\.display_name", key):
                result.setdefault(owner_of(path), set()).add(entry["source"])
    return result


@lru_cache(maxsize=None)
def protected(names):
    phrases = {term for group in PROPER.values() for term in group} | set(names)
    return re.compile(r"(?<!\w)(?:" + "|".join(re.escape(p) for p in sorted(phrases, key=len, reverse=True))
                      + r")(?!\w)")


def sentence_case(label, names):
    keep = {index for match in protected(names).finditer(label) for index in range(*match.span())}
    first = WORD.search(label)

    def convert(match):
        word = match[0]
        if match.start() in keep:
            return word
        if word in ("Id", "Ids", "Api", "Json", "Url", "Urls", "Mime", "Html", "Sql", "Xml"):
            return {"Ids": "IDs", "Urls": "URLs"}.get(word, word.upper())
        if match.start() == first.start():
            return word
        if word.isupper() or any(char.isupper() for char in word[1:]):
            return word
        return word.lower() if word.istitle() and len(word) > 1 else word

    return WORD.sub(convert, label)


# Product shorthand is meaningful only in the owning interface.
OWNER_NAMES = {
    "EasyPostDataProvider": {"Return Receipt"},
    "BflDataProvider": {"fine-tuned Ultra"},
    "BflRestClient": {"fine-tuned Ultra"},
    "FhirRestDataProvider": {"Bundle", "Observation", "Patient"},
    "BaseLinkerDataProvider": {"Connect"},
    "ConvertApiDataProvider": {"Excel", "Word"},
    "GoogleDriveDataProvider": {"Usage in Drive", "Excel", "Word"},
    "GoogleRestClient": {"Full Drive access"},
    "StabilityAiDataProvider": {"Generate Core", "Generate Ultra", "Fast 3D", "Point Aware 3D", "Audio 2", "Audio 3"},
    "StabilityAiRestClient": {"Generate Core", "Generate Ultra", "Fast 3D", "Point Aware 3D", "Audio 2", "Audio 3"},
}


def names_for(apps, owner):
    # A one-word app name can also be an ordinary word in another module.
    provider = owner.removesuffix("RestClient") + "DataProvider" if owner.endswith("RestClient") else owner
    app_names = {name for names in apps.values() for name in names if " " in name}
    return tuple(sorted(app_names | OWNER_NAMES.get(owner, set()) | apps.get(owner, set()) | apps.get(provider, set())))


class ProviderDisplayLabels(unittest.TestCase):
    def test_examples(self):
        names = ("Google Drive",)
        self.assertEqual(sentence_case("Get Google Drive File ID", names), "Get Google Drive file ID")
        self.assertEqual(sentence_case("Page Number", names), "Page number")
        self.assertEqual(sentence_case("OAuth2 Client Options", names), "OAuth2 client options")
        self.assertEqual([label for _, _, label in sources(
            '# "display_name": "Not Here",\n{"display_name": "Page Number", "value": "Page Number"}')],
            ["Page Number"])

    def test_literal_concatenation(self):
        text = """
            {"display_name": "Shared " + "Drive", "value": "unchanged"},
            {"display_name": "Next " "Page"},
            {"display_name": "Search " + user_input},
        """
        self.assertEqual(["Shared Drive", "Next Page"], [label for _, _, label in sources(text)])

    def test_saved_choice_only(self):
        record = '{"value": "api_key", "display_name": "API Key"}'
        self.assertTrue(saved_choice("PineconeDataProvider", "API Key", record, record.index("API Key")))
        self.assertFalse(saved_choice("OtherDataProvider", "API Key", record, record.index("API Key")))
        key = "app.example.option.auth.allowed-value.c3RyaW5nOmFwaV9rZXk.display_name"
        self.assertTrue(saved_catalog_choice("PineconeDataProvider", key, "API Key"))
        self.assertFalse(saved_catalog_choice("PineconeDataProvider", "option.auth.display_name", "API Key"))

    def test_generated_presentation(self):
        # The provider owns these display names. An OpenAPI schema property named display_name is wire data.
        paths = (
            "FhirRestDataProvider/fhir/r4/resource-metadata.json",
            "GoogleDocumentAiDataProvider/google-document-ai-manifest.json",
            "StabilityAiRestClient/stability-presentation.json",
        )
        apps = app_names()
        for relative in paths:
            names = names_for(apps, owner_of(QLIB / relative))

            def check_record(record):
                label = record.get("display_name")
                if isinstance(label, str):
                    self.assertEqual(label, sentence_case(label, names), f"{relative}: {label}")
                return record

            json.loads((QLIB / relative).read_text(), object_hook=check_record)

    def test_english_display_labels(self):
        apps = app_names()
        failures = []
        for path in sorted(QLIB.rglob("*")):
            if path.suffix not in (".qc", ".qm"):
                continue
            text = path.read_text()
            owner = owner_of(path)
            names = names_for(apps, owner)
            for start, _, label in sources(text):
                if saved_choice(owner, label, text, start):
                    continue
                expected = sentence_case(label, names)
                if expected != label:
                    failures.append(f"{path.relative_to(QLIB)}:{text.count(chr(10), 0, start) + 1}: {label} -> {expected}")
        for path, messages in catalogs():
            owner = owner_of(path)
            names = names_for(apps, owner)
            for key, entry in messages.items():
                label = entry["source"]
                if not key.endswith(".display_name"):
                    continue
                if saved_catalog_choice(owner, key, label):
                    continue
                expected = sentence_case(label, names)
                if expected != label or entry["message"] != label:
                    failures.append(f"{path.relative_to(QLIB)} {key}: {label} -> {expected}")
        if failures:
            self.fail(f"{len(failures)} caption mismatches\n" + "\n".join(failures[:100]))


if __name__ == "__main__":
    unittest.main()
