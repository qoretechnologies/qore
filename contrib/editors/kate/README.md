# KDE Kate Support for Qore (KSyntaxHighlighting + QLS LSP)

Provides:
- [qore.xml](qore.xml) — `KSyntaxHighlighting` definition for Qore (instant highlighting, code folding, and `Qore` mode detection for all Qore file extensions)
- [lspclient-settings.json](lspclient-settings.json) — Kate built-in **LSP Client** config connecting to `qls` (semantic tokens, completion, hover docs, diagnostics, go-to-definition, outline, and formatting)

When you first open a Qore file, Kate may ask for permission to start the language server. Check the command and approve your trusted `qls` executable to enable language features.

## Automatic Setup

Run `qore-setup-editors --kate` (or `qore-setup-editors` to configure all detected editors):

```bash
qore-setup-editors --kate
```

This installs `qore.xml` into `~/.local/share/org.kde.syntax-highlighting/syntax/`, merges `lspclient-settings.json` into `~/.config/kate/lspclient/settings.json`, and enables `lspclientplugin=true` in `~/.config/katerc`.

## Manual Setup

1. Open Kate → **Settings → Configure Kate → Plugins** and ensure **LSP Client** is enabled.
2. Open **Settings → Configure Kate → LSP Client → User Server Settings** and merge [lspclient-settings.json](lspclient-settings.json).
3. Ensure `qls` is on your `PATH`.

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
