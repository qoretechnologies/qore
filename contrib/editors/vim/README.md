# Classic Vim Support for Qore

Provides filetype detection (`ftdetect/qore.vim`), regex syntax highlighting (`syntax/qore.vim`), indentation (`indent/qore.vim`), and buffer defaults (`ftplugin/qore.vim`) for classic Vim (and as a non-tree-sitter fallback in Neovim).

## Installation

### Native Vim 8+ packages

```bash
mkdir -p ~/.vim/pack/qore/start
ln -s /path/to/qore/contrib/editors/vim ~/.vim/pack/qore/start/qore
```

### LSP (`qls`) in Classic Vim

With [vim-lsp](https://github.com/prabirshrestha/vim-lsp):

```vim
if executable('qls')
  au User lsp_setup call lsp#register_server({
      \ 'name': 'qls',
      \ 'cmd': {server_info -> ['qls']},
      \ 'allowlist': ['qore'],
      \ })
endif
```

Or with [coc.nvim](https://github.com/neoclide/coc.nvim) in `coc-settings.json`:

```json
{
  "languageserver": {
    "qls": {
      "command": "qls",
      "filetypes": ["qore"]
    }
  }
}
```

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
