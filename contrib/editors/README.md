# Editor & IDE Support for Qore

## Quick Setup (Emacs 29+, Neovim, Classic Vim, Helix, Kate, Zed)

Run `qore-setup-editors` (or `./bin/qore-setup-editors` from a source checkout) to automatically compile `tree-sitter-qore` and configure filetype detection, syntax highlighting, indentation, and `qls` LSP for all detected editors on your system:

```bash
qore-setup-editors
```

Use `--emacs`, `--neovim`, `--vim`, `--helix`, `--kate`, `--zed`, or `--dry-run` to target specific editors or preview changes.

> **Package note**: On Debian/Ubuntu (`libqore-dev`) and Fedora/openSUSE (`qore-devel`), the `tree-sitter-qore` grammar and queries used by Emacs, Neovim, Helix, and Zed are shipped in the development package (not pulled in by `qore-misc-tools`). Classic Vim and KDE Kate work with `qore-misc-tools` alone.

## Architecture

Qore ships two core building blocks that power all modern editors without duplicating language parsers:

1. **Tree-sitter grammar & queries** — maintained in [`modules/astparser/grammars/tree-sitter-qore/`](../../modules/astparser/grammars/tree-sitter-qore/) and automatically mirrored to [`qoretechnologies/tree-sitter-qore`](https://github.com/qoretechnologies/tree-sitter-qore).
   - `queries/highlights.scm` — syntax highlighting
   - `queries/indents.scm` — automatic indentation
   - `queries/folds.scm` — code folding
   - `queries/locals.scm` — scopes, definitions, references
   - `queries/textobjects.scm` — function/class/parameter/loop/comment text objects
2. **Qore Language Server (`qls`)** — shipped with Qore 3.0+ ([`qlib/QLS/`](../../qlib/QLS/), [`bin/qls`](../../bin/qls)), providing LSP diagnostics, completion, hover, go-to-definition, rename, formatting, and **`textDocument/semanticTokens`** over stdio.

Zed uses its own [indentation and text object queries](zed/languages/qore/) alongside the shared highlighting, folding and locals queries.

## Supported Editors

| Editor / IDE | Directory | Highlighting | LSP (`qls`) |
| :--- | :--- | :--- | :--- |
| **Emacs (29+)** | [emacs/](emacs/) | Built-in `treesit` (`qore-ts-mode.el`) | Built-in `eglot` & `lsp-mode` |
| **Neovim** | [neovim/](neovim/) | `nvim-treesitter` (`tree-sitter-qore`) | `vim.lsp.config` / `nvim-lspconfig` |
| **Classic Vim** | [vim/](vim/) | Regex `syntax/qore.vim` + `indent/qore.vim` | `vim-lsp` / `coc.nvim` |
| **Helix** | [helix/](helix/) | Built-in tree-sitter (`languages.toml`) | Built-in LSP |
| **KDE Kate** | [kate/](kate/) | `KSyntaxHighlighting` (`qore.xml`) + LSP semantic tokens | Built-in LSP Client (`settings.json`) |
| **Zed** | [zed/](zed/) | Built-in tree-sitter (`extension.toml`) | Built-in LSP ([zed-qore](https://github.com/qoretechnologies/zed-qore)) |
| **Sublime Text** | [sublime/](sublime/) | TextMate (`qore.tmLanguage`) | `LSP` package |
| **JetBrains IDEs** | [jetbrains/](jetbrains/) | Built-in TextMate Bundles | `LSP4IJ` plugin |
| **Eclipse IDE** | [eclipse/](eclipse/) | `org.qore.eclipse` (TM4E) | `org.qore.eclipse` (LSP4E + `qls`) |
| **VS Code** | [qore-vscode](https://github.com/qoretechnologies/qore-vscode) | TextMate + QLS semantic tokens | Built-in QLS client |

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
