"""Check English display labels on connection options (qore#8120)."""

import json
from pathlib import Path
import re
import unittest


QLIB = Path(__file__).resolve().parents[3] / "qlib"
OPTION = re.compile(r"<(?:ConnectionProvider::)?ConnectionOptionInfo>\s*\{|"
                    r"\bconnection_option_override\s*\([^,{}]+,\s*\{")
TOKEN = re.compile(r'#[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', re.S)
LITERAL = re.compile(r'\s*:\s*"([^"\\]*)"')
OPTION_MESSAGE = re.compile(r"^(?:app\.[^.]+\.)?connection\.(?:.*\.)?option\.[^.]+\.display_name$")
WORD = re.compile(r"Content-Type|[A-Za-z][A-Za-z0-9]*")
# Product names and protocol terms can appear after the first word. Mixed-case
# names (OAuth2, WebSocket) and uppercase acronyms are preserved automatically.
PROPER_NAMES = {
    "Anthropic", "Basic", "Content-Type", "Entra", "Freshsales", "Google", "Gorgias",
    "Kafka", "Kerberos", "Mews", "Negotiate", "Swagger", "URLs", "Zeyos",
}


def sentence_case(label):
    def normalize(match):
        word = match.group()
        if word == "OpenApi":
            return "OpenAPI"
        if match.start() == 0 or word in PROPER_NAMES or word.isupper() or not word.istitle():
            return word
        return word.lower()

    return WORD.sub(normalize, label)


def option_labels(source):
    """Yield direct display_name literals, skipping nested allowed-value hashes."""
    for option in OPTION.finditer(source):
        depth = 1
        for token in TOKEN.finditer(source, option.end()):
            text = token.group()
            if text == "{":
                depth += 1
            elif text == "}":
                depth -= 1
                if not depth:
                    break
            elif depth == 1 and text == '"display_name"':
                value = LITERAL.match(source, token.end())
                if value:
                    yield value
                break


class ConnectionOptionLabelsTest(unittest.TestCase):
    def test_source_labels(self):
        failures = []
        for path in QLIB.rglob("*"):
            if path.suffix in (".qm", ".qc"):
                for value in option_labels(path.read_text()):
                    label = value[1]
                    if sentence_case(label) != label:
                        failures.append(f"{path.relative_to(QLIB)}: {label} -> {sentence_case(label)}")
        self.assertFalse(failures, "\n" + "\n".join(failures))

    def test_catalog_labels(self):
        for root in QLIB.glob("**/data-provider.*/root.json"):
            messages = json.loads(root.read_text())["locales"]["root"]["messages"]
            labels = {key: entry["source"] for key, entry in messages.items() if OPTION_MESSAGE.fullmatch(key)}
            if not labels:
                continue
            for key, label in labels.items():
                self.assertEqual(label, sentence_case(label), f"{root}: {key}")
                self.assertEqual(messages[key]["message"], label, f"{root}: {key}")
            for path in root.parent.glob("*.json"):
                if path == root:
                    continue
                for locale in json.loads(path.read_text())["locales"].values():
                    for key, entry in locale["messages"].items():
                        if OPTION_MESSAGE.fullmatch(key):
                            self.assertEqual(entry["source"], labels.get(key), f"{path}: {key}")


if __name__ == "__main__":
    unittest.main()
