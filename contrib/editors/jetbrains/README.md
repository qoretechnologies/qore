# JetBrains IDEs Support for Qore (TextMate Bundle + LSP4IJ)

Works across IntelliJ IDEA, CLion, PyCharm, WebStorm, GoLand, Rider, and Android Studio without needing a custom IntelliJ plugin.

## 1. Syntax Highlighting (Built-in TextMate Bundles)

All JetBrains IDEs ship with the **TextMate Bundles** plugin enabled by default:

1. Clone or download [qore-vscode](https://github.com/qoretechnologies/qore-vscode) (which contains `package.json`, `qore.configuration.json`, and `syntaxes/qore.tmLanguage.json`).
2. Open **Settings / Preferences → Editor → TextMate Bundles**.
3. Click **+** and select the `qore-vscode` directory.
4. Click **Apply**. All Qore file extensions (`.q`, `.qm`, `.qr`, `.qtest`, `.qc`, etc.) immediately get syntax highlighting and bracket/comment support.

## 2. LSP Support (`qls` via LSP4IJ)

1. Install the free **LSP4IJ** plugin from the JetBrains Marketplace.
2. Open **Settings / Preferences → Languages & Frameworks → Language Servers (LSP4IJ)** (IntelliJ IDEA 2026.3 also has a separate built-in **Language Servers** page) and click **+** (New Language Server):
   - **Name**: `QLS (Qore Language Server)`
   - **Command**: `qls` (or `/usr/local/bin/qls`)
   - **Mappings → File name patterns**:
     `*.q;*.qm;*.qr;*.qtest;*.qc;*.ql;*.qsd;*.qfd;*.qwf;*.qjob;*.qclass;*.qconst;*.qconn;*.qsm;*.qstep;*.qmc`
   - **Language ID**: `qore`
3. Click **Apply**. You now get QLS semantic tokens, hover docs, completion, signature help, diagnostics, go-to-definition, find references, rename, and formatting.

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
