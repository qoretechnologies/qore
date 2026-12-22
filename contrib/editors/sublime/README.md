# Sublime Text Support for Qore (TextMate + QLS)

## Syntax Highlighting

Sublime Text 4 needs a TextMate plist and a file association. Open **Preferences → Browse Packages** to find the Packages directory. The grammar goes in `Packages/User/Qore/`. Sublime reads syntax settings only at the top level of a package, so the file associations go in `Packages/User/qore.sublime-settings`.

From the root of [qore-vscode](https://github.com/qoretechnologies/qore-vscode), replace `/path/to/Packages` with that directory and run the command below. It replaces both files. If you already have custom settings, merge the extensions into your existing file instead of overwriting it.

```bash
python3 - "/path/to/Packages/User/Qore" <<'PYTHON'
import json
import plistlib
import sys
from pathlib import Path

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
grammar = json.loads(Path("syntaxes/qore.tmLanguage.json").read_text(encoding="utf-8"))
(out / "qore.tmLanguage").write_bytes(plistlib.dumps(grammar))
extensions = "q qm qr qtest qc ql qsd qfd qwf qjob qclass qconst qconn qsm qstep qmc".split()
(out.parent / "qore.sublime-settings").write_text(json.dumps({"extensions": extensions}), encoding="utf-8")
PYTHON
```

Reopen a `.qr` file and check that the syntax selector shows **Qore**.

## LSP (`qls`)

1. Install the **LSP** package via Package Control.
2. Open **Preferences → Package Settings → LSP → Settings** and merge [LSP-qls.sublime-settings](LSP-qls.sublime-settings).
3. Ensure `qls` is on your `PATH`. Sublime's `LSP` package automatically uses QLS's `textDocument/semanticTokens` for semantic highlighting as well as completion, hover, diagnostics, and go-to-definition.

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
