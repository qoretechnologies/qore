# Sublime Text Support for Qore (TextMate + QLS)

## Syntax Highlighting

Sublime Text reads TextMate `.tmLanguage` grammars natively:

1. Copy `syntaxes/qore.tmLanguage.json` from [qore-vscode](https://github.com/qoretechnologies/qore-vscode) (or convert to `.tmLanguage` plist via `plistlib`/PackageDev if using older Sublime builds) into your Sublime `Packages/User/Qore/` directory.

## LSP (`qls`)

1. Install the **LSP** package via Package Control.
2. Open **Preferences → Package Settings → LSP → Settings** and merge [LSP-qls.sublime-settings](LSP-qls.sublime-settings).
3. Ensure `qls` is on your `PATH`. Sublime's `LSP` package automatically uses QLS's `textDocument/semanticTokens` for semantic highlighting as well as completion, hover, diagnostics, and go-to-definition.
