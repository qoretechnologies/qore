# Neovim Support for Qore (Tree-sitter + QLS)

Provides Qore filetype detection, `nvim-treesitter` registration for [`tree-sitter-qore`](https://github.com/qoretechnologies/tree-sitter-qore), and `qls` LSP setup (supporting both Neovim 0.11+ `vim.lsp.config` and `nvim-lspconfig`).

## Automatic Setup (Stock Neovim 0.11+ — Zero Plugins Required)

```bash
qore-setup-editors --neovim
```

This compiles `qore.so`, installs all 5 tree-sitter queries (`highlights`, `indents`, `folds`, `locals`, `textobjects`), and installs the Neovim package into `~/.config/nvim/pack/qore/start/qore/`. Opening any Qore file automatically detects `filetype=qore`, starts built-in tree-sitter highlighting, and attaches `qls` via native `vim.lsp.config`.

## Setup with `lazy.nvim`

```lua
{
  dir = "/path/to/qore/contrib/editors/neovim",
  ft = "qore",
  dependencies = { "nvim-treesitter/nvim-treesitter" },
  config = function()
    require("qore").setup({
      qls_cmd = { "qls" },
    })
  end,
}
```

## Installing the Tree-sitter Grammar & Queries

1. Run `:TSInstall qore` inside Neovim.
2. Symlink or copy the queries from `modules/astparser/grammars/tree-sitter-qore/queries/` (or `/usr/share/qore/treesitter/tree-sitter-qore/queries/`) into your Neovim runtime path:

```bash
mkdir -p ~/.config/nvim/queries
ln -s /path/to/qore/modules/astparser/grammars/tree-sitter-qore/queries ~/.config/nvim/queries/qore
```

This enables `highlights.scm`, `indents.scm`, `folds.scm`, `locals.scm`, and `textobjects.scm` alongside QLS semantic tokens, completion, hover, diagnostics, and go-to-definition.

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
