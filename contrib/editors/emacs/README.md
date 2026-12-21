# Emacs Support for Qore (`qore-ts-mode`)

`qore-ts-mode.el` provides syntax highlighting, indentation, Imenu, defun navigation, and QLS (LSP) integration for Emacs 29+ using Emacs's built-in tree-sitter (`treesit`) support.

## Requirements

- Emacs 29.1+ built with tree-sitter support (`(treesit-available-p)` returns `t`)
- A C compiler (for one-time grammar compilation)
- Optional: `qls` (installed with Qore 3.0+) for LSP code intelligence

## Automatic Setup

```bash
qore-setup-editors --emacs
```

This compiles and installs `libtree-sitter-qore`, copies `qore-ts-mode.el` into `~/.emacs.d/lisp/`, and updates `~/.emacs.d/init.el`. Interactive Qore buffers automatically enable tree-sitter highlighting, indentation, Imenu, and built-in `eglot` with `qls` (set `(setq qore-ts-mode-auto-eglot nil)` if you prefer `lsp-mode` or manual LSP startup).

## Manual Setup

Add this directory to your `load-path` in `init.el`:

```elisp
(add-to-list 'load-path "/path/to/qore/contrib/editors/emacs")
(require 'qore-ts-mode)
```

Install the grammar once:

```
M-x qore-ts-mode-install-grammar
```

### Enabling LSP (`qls`)

**Built-in Eglot (Emacs 29+):**

```elisp
(add-hook 'qore-ts-mode-hook #'eglot-ensure)
```

**Or `lsp-mode` (with LSP semantic tokens):**

```elisp
(setq lsp-semantic-tokens-enable t)
(add-hook 'qore-ts-mode-hook #'lsp-deferred)
```

If `qls` is not on your `PATH`, customize `qore-ts-mode-qls-command`:

```elisp
(setq qore-ts-mode-qls-command '("/usr/local/bin/qls"))
```

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
