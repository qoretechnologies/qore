# tree-sitter-qore

[Tree-sitter](https://tree-sitter.github.io/tree-sitter/) grammar and syntax highlighting queries for the [Qore](https://qore.org) programming language.

> **Read-only mirror**: This repository is automatically synced from [`modules/astparser/grammars/tree-sitter-qore/`](https://github.com/qoretechnologies/qore/tree/develop/modules/astparser/grammars/tree-sitter-qore) in [qoretechnologies/qore](https://github.com/qoretechnologies/qore).
> Please submit issues and pull requests to [qoretechnologies/qore](https://github.com/qoretechnologies/qore).

## Included

- `grammar.js` — tree-sitter grammar for Qore
- `src/parser.c`, `src/scanner.c` — generated C parser and external scanner
- `queries/highlights.scm` — syntax highlighting queries using standard tree-sitter capture names (Neovim, Helix, Zed)
- `tree-sitter.json`, `package.json` — grammar metadata and file extensions (`.q`, `.qm`, `.qr`, `.qtest`, `.qc`, `.ql`, `.qsd`, `.qfd`, `.qwf`, `.qjob`, `.qclass`, `.qconst`, `.qconn`, `.qsm`, `.qstep`, `.qmc`)

## Editor Integration

For full code intelligence (diagnostics, completion, hover, go-to-definition, semantic tokens, formatting), pair this grammar with Qore's Language Server (`qls`), which is included with Qore 3.0+.

### Emacs (29+)

Register the grammar source with built-in `treesit`:

```elisp
(add-to-list 'treesit-language-source-alist
             '(qore "https://github.com/qoretechnologies/tree-sitter-qore"))
```

Then run `M-x treesit-install-language-grammar RET qore RET`.

### Neovim

Point `nvim-treesitter` at this repository and copy `queries/highlights.scm` to your runtime path under `queries/qore/highlights.scm`.

### Helix

Add a `[[language]]` and `[[grammar]]` entry in `~/.config/helix/languages.toml` pointing `source.git` to `https://github.com/qoretechnologies/tree-sitter-qore`, copy `queries/highlights.scm` to `~/.config/helix/runtime/queries/qore/highlights.scm`, and run `hx --grammar fetch && hx --grammar build`.

## License

LGPL-2.1 — see [LICENSE](LICENSE).
