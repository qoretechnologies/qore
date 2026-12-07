#!/usr/bin/env python3
# Generates whitespace-pretokenizer-hf.json, the Hugging Face reference of whitespace-pretokenizer.qtest (qore#8765).
#
#   python3 -m venv venv && venv/bin/pip install tokenizers==0.23.3
#   venv/bin/python -I gen-whitespace-pretokenizer-hf.py > whitespace-pretokenizer-hf.json
#
# Each case is encoded by a WordPiece tokenizer with the case's pre-tokenizer, whose vocabulary has every pre-token
# of every case, so that the tokens are the pre-tokens.  Hugging Face's Python API gives character offsets; they
# are converted to the UTF-8 byte offsets that Qore gives.

import json
import tokenizers
from tokenizers import Tokenizer

CASES = [
    # ASCII text: runs of punctuation and symbols are one token; the underscore is a word character
    ("Whitespace", "Hello, world!! How's it going?... (a+b)*c=d_e [x] {y} <z> 3.14 $100 #1 @me ~/a|b\\c"),
    # letters and combining marks of other scripts
    ("Whitespace", "naïve café Straße Ǆemal e\u0301té ﬁne"),
    # decimal digits and letter numbers are word characters, the other numbers are not
    ("Whitespace", "123 ٣٤ ३ x² ½ Ⅳ ⑴ 4th ¹²³"),
    # symbols, U+2581 and emoji are not word characters
    ("Whitespace", "▁hello ▁▁ a▁b €5 ©™ 😀😀 a😀b → ±× ^`"),
    # mixed scripts with punctuation
    ("Whitespace", "猫はかわいい。Привет, мир! مرحبا، بالعالم 안녕하세요?«ναι» שלום־עולם"),
    # whitespace (NEL, the Unicode spaces and separators, the ASCII controls tab to carriage return), and controls
    # and format characters that are not whitespace (FS, US, BEL, U+180E; not NUL, which a Qore hash key cannot hold)
    ("Whitespace", "a\u0085b\u00a0c\u3000d\u2028e\u2029f\tg\u000bh\u000ci\rj\nk\u001cl\u001fm\u0007n\u180eo"),
    # the joiners and the circled and squared Latin letters are word characters, the other format characters and
    # symbols are not
    ("Whitespace", "a\u200db a\u200cb a\u00adb a\u200bb a\u2060b Ⓐⓩⓑ🅐🅩🄰🄉🅰🆉x ⓪ 🅰 ㉑ ⒜"),
    # connector punctuation is a word character, the dashes are not
    ("Whitespace", "snake_case a‿b a⁀b a－b a—b a‐b ＿x"),
    # WhitespaceSplit splits on the same whitespace
    ("WhitespaceSplit", "a\u0085b\u00a0c d\u001ce\u180ef\u2028g, h!"),
]


def pretokens(kind, text):
    pre = getattr(tokenizers.pre_tokenizers, kind)()
    return [t for t, _ in pre.pre_tokenize_str(text)]


def byte_offsets(text, offsets):
    return [[len(text[:s].encode()), len(text[:e].encode())] for s, e in offsets]


def wordpiece(vocab):
    return {"type": "WordPiece", "unk_token": "[UNK]", "vocab": vocab, "continuing_subword_prefix": "##",
        "max_input_chars_per_word": 100}


vocab = {"[UNK]": 0}
for kind, text in CASES:
    for t in pretokens(kind, text):
        vocab.setdefault(t, len(vocab))

cases = []
for kind, text in CASES:
    tok = Tokenizer.from_str(json.dumps({"version": "1.0", "model": wordpiece(vocab), "pre_tokenizer": {"type": kind}}))
    enc = tok.encode(text, add_special_tokens=False)
    assert enc.tokens == pretokens(kind, text)
    cases.append({"pre_tokenizer": kind, "text": text, "tokens": enc.tokens,
        "offsets": byte_offsets(text, enc.offsets)})

# the example of qore#8765: the U+2581 that the Prepend normalizer adds is a token of its own
prepend_vocab = {"[UNK]": 0, "▁": 1, "w1": 2}
prepend_text = "w0 w1"
tok = Tokenizer.from_str(json.dumps({"version": "1.0", "model": wordpiece(prepend_vocab),
    "normalizer": {"type": "Prepend", "prepend": "▁"}, "pre_tokenizer": {"type": "Whitespace"}}))
enc = tok.encode(prepend_text, add_special_tokens=False)

print(json.dumps({
    "generator": "gen-whitespace-pretokenizer-hf.py",
    "tokenizers_version": tokenizers.__version__,
    "vocab": vocab,
    "cases": cases,
    "prepend": {"vocab": prepend_vocab, "text": prepend_text, "tokens": enc.tokens, "ids": enc.ids},
}, ensure_ascii=True, indent=1))
