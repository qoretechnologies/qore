# Zed Extension for Qore (Tree-sitter + QLS)

Provides Qore syntax highlighting (via [`tree-sitter-qore`](https://github.com/qoretechnologies/tree-sitter-qore)) and LSP code intelligence (via `qls`) for [Zed](https://zed.dev). Mirrored to [`qoretechnologies/zed-qore`](https://github.com/qoretechnologies/zed-qore).

## Local Dev Installation

1. Stage the dev extension with shared highlighting, folding and locals queries plus Zed-specific indentation and Vim text objects.

```bash
qore-setup-editors --zed
```

2. Ensure Rust's `wasm32-wasip2` target is installed (`rustup target add wasm32-wasip2`) and `rustup` is on `PATH`.
3. In Zed, open the Command Palette (`Ctrl+Shift+P`) and run **zed: install dev extension**, then select `~/.local/share/qore/zed-qore`.
4. Ensure `qls` is on your `PATH` (installed with Qore 3.0+).

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
